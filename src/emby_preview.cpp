// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"

#include "emby_items.h"
#include "emby_media.h"
#include "emby_request.h"
#include "mediabrowser_preview.h"
#include "stash_images.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {
using namespace server_json;
using Reason = MovieTvError::Reason;

struct Thumbnail {
  int64_t ticks;
  std::string tag;
  int64_t ms() const { return ticks / 10000; }
};

std::vector<Thumbnail> thumbnails(const std::string& bytes, int64_t duration) {
  if (bytes.empty() || bytes.size() > (2u << 20)) return {};
  const auto data = json::parse(bytes, nullptr, false);
  const auto& rows = array(data, "Thumbnails");
  if (rows.size() > 16384) return {};
  std::vector<Thumbnail> result;
  for (const auto& row : rows) {
    const auto pos = row.find("PositionTicks");
    if (pos == row.end() || !pos->is_number_integer()) return {};
    Thumbnail sample{pos->get<int64_t>(), text(row, "ImageTag")};
    if (sample.ticks < 0 || sample.ms() > duration || !emby::key(sample.tag) ||
        (result.empty() ? sample.ticks != 0 : sample.ms() <= result.back().ms())) return {};
    result.push_back(std::move(sample));
  }
  return result;
}

MovieTvPreview::Result unavailable(MovieTvError error) {
  if (error.reason == Reason::InvalidReply || error.reason == Reason::PlaybackDenied) return {};
  return error;
}
}  // namespace

void emby::previewData(const json& source, MovieTvPart& part) {
  // Availability isn't advertised on the item. Read the index lazily
  // when the viewer first points at this file on the seek bar.
  part.previewIndex = "/Items/" + part.id + "/ThumbnailSet?Width=320&MediaSourceId=" + part.sourceId;
  std::optional<double> intro;
  for (const auto& row : array(source, "Chapters")) {
    const auto type = text(row, "MarkerType");
    const auto time = mediabrowser::seconds(row, "StartPositionTicks");
    if (!row.contains("MarkerType") || type == "Chapter") {
      mediabrowser::chapter(part, row, time);
    } else if (type == "IntroStart") {
      intro = time;
    } else if (type == "IntroEnd") {
      if (intro && *intro >= 0 && *intro < time && time <= part.duration && part.segments.size() < 64)
        part.segments.push_back({TitleSegment::Kind::Intro, *intro, time});
      intro.reset();
    } else if (type == "CreditsStart" && time > 0 && time < part.duration && part.segments.size() < 64) {
      part.segments.push_back({TitleSegment::Kind::Credits, time, part.duration});
    }
  }
}

MovieTvResult<TitleTimeline> EmbyClient::timeline(const MovieTvServer&, const MovieTvOrigin&,
                                                  const MovieTvTitle&, const MovieTvVersion& version,
                                                  Cancel cancel) const {
  TitleTimeline timeline;
  for (size_t i = 0; i < version.parts.size(); ++i) {
    if (cancel) return MovieTvError{Reason::Unreachable};
    const auto& part = version.parts[i];
    const auto begin = streamPartSpan(version, i).begin;
    mediabrowser::chapters(timeline, part, begin);
    for (const auto& m : part.segments) {
      if (timeline.segments.size() == 64) break;
      timeline.segments.push_back({m.kind, begin + m.begin, begin + m.end});
    }
  }
  return timeline;
}

MovieTvClient::Preview EmbyClient::preview(const MovieTvPlay& play) const {
  if (!emby::key(play.item) || !emby::key(play.version)) return {};
  return [id = play.server, index = std::string{}, frames = std::vector<Thumbnail>{}](
             const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvPart& part,
             int64_t ms, Cancel cancel) mutable -> MovieTvPreview::Result {
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (server.id != id || !emby::key(part.id) || !emby::key(part.sourceId) || ms < 0)
      return MovieTvError{Reason::InvalidAddress};
    if (!(part.duration > 0 && part.duration <= emby::kMaxFileSeconds) || part.previewIndex.empty()) return {};
    const auto duration = std::llround(part.duration * 1000);
    if (ms >= duration) return {};
    if (index != part.previewIndex) {
      auto reply = emby::previewBytes(server, origin, part.previewIndex, cancel, 2000);
      if (cancel) return MovieTvError{Reason::Unreachable};
      if (auto* error = std::get_if<MovieTvError>(&reply)) return unavailable(*error);
      frames = thumbnails(std::get<std::string>(reply), duration);
      index = part.previewIndex;
    }
    const auto next = std::upper_bound(frames.begin(), frames.end(), ms,
        [](int64_t t, const Thumbnail& sample) { return t < sample.ms(); });
    if (next == frames.begin()) return {};
    const auto& frame = *std::prev(next);
    const auto path = "/Items/" + part.id + "/Images/Thumbnail?MaxWidth=320&PositionTicks=" +
                      std::to_string(frame.ticks) + "&Tag=" + frame.tag + "&MediaSourceId=" + part.sourceId;
    auto reply = emby::previewBytes(server, origin, path, cancel, 2000);
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (auto* error = std::get_if<MovieTvError>(&reply)) return unavailable(*error);
    MovieTvPreview::Image image;
    image.beginMs = frame.ms();
    image.endMs = next == frames.end() ? duration : next->ms();
    if (!decodePreviewJpeg(std::get<std::string>(reply), image.pixels, image.width, image.height)) return {};
    if (cancel) return MovieTvError{Reason::Unreachable};
    return image;
  };
}
