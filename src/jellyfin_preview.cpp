#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_media.h"
#include "jellyfin_request.h"
#include "stash_images.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>

namespace {
using namespace server_json;
using Reason = MovieTvError::Reason;
using Clock = std::chrono::steady_clock;
using Image = MovieTvPreview::Image;

double seconds(const json& row, const char* name) {
  const auto it = row.find(name);
  if (it == row.end() || !it->is_number_integer()) return -1;
  return it->get<double>() / 10000000;
}

int integer(const json& row, const char* name) {
  const auto it = row.find(name);
  if (it == row.end() || !it->is_number_integer()) return -1;
  const auto value = it->get<double>();
  return value >= 0 && value <= INT_MAX ? static_cast<int>(value) : -1;
}

void markers(TitleTimeline& timeline, const MovieTvPart& part, double begin, const std::string& bytes) {
  if (bytes.empty() || bytes.size() > (64u << 10)) return;
  const auto data = json::parse(bytes, nullptr, false);
  const auto& rows = array(data, "Items");
  // A partial list can hide a conflicting interval.
  if (rows.size() > 64 - timeline.segments.size() || integer(data, "StartIndex") != 0 ||
      integer(data, "TotalRecordCount") != int(rows.size())) return;
  using Kind = MovieTvSegment::Kind;
  for (const auto& row : rows) {
    const auto type = text(row, "Type");
    if ((type != "Intro" && type != "Outro") || text(row, "ItemId") != part.id) continue;
    const double start = seconds(row, "StartTicks"), end = seconds(row, "EndTicks");
    if (start >= 0 && start < end && end <= part.duration)
      timeline.segments.push_back({type == "Intro" ? Kind::Intro : Kind::Credits, begin + start, begin + end});
  }
}

struct Grid {
  int width, height, columns, rows, count, interval;

  static std::optional<Grid> parse(const json& data, int64_t durationMs) {
    Grid g{integer(data, "Width"), integer(data, "Height"), integer(data, "TileWidth"),
           integer(data, "TileHeight"), integer(data, "ThumbnailCount"), integer(data, "Interval")};
    if (g.width <= 0 || g.height <= 0 || g.columns <= 0 || g.rows <= 0 || g.count <= 0 || g.interval <= 0 ||
        g.width > PreviewSheet::kMaxSide / g.columns || g.height > PreviewSheet::kMaxSide / g.rows ||
        g.width * g.height > 1280 * 1280 || g.width * g.columns * g.height * g.rows > PreviewSheet::kMaxPixels)
      return {};
    // A fractional tail can outlast the last sample. Never fill a long
    // gap with the final picture or use black padding as another cell.
    const int64_t coverage = int64_t(g.count) * g.interval;
    if (durationMs <= coverage - g.interval || durationMs >= coverage + g.interval) return {};
    return g;
  }

  std::string index() const {
    return json{{"Width", width}, {"Height", height}, {"TileWidth", columns}, {"TileHeight", rows},
                {"ThumbnailCount", count}, {"Interval", interval}}.dump();
  }
};

struct Sheet {
  std::string path, index;
  PreviewSheet image;
};
}  // namespace

void jellyfin::previewData(const json& detail, MovieTvPart& part) {
  for (const auto& row : array(detail, "Chapters")) {
    if (part.chapters.size() == 256) break;
    const auto start = seconds(row, "StartPositionTicks");
    if (!(start >= 0 && start < part.duration)) continue;
    const auto label = text(row, "Name");
    size_t n = std::min<size_t>(label.find('\0'), 256);
    while (n && n < label.size() && (label[n] & 0xc0) == 0x80) --n;
    part.chapters.push_back({start, label.substr(0, n)});
  }

  const auto& sizes = member(member(detail, "Trickplay"), part.sourceId.c_str());
  const auto duration = std::llround(part.duration * 1000);
  std::optional<Grid> best;
  for (auto it = sizes.begin(); it != sizes.end(); ++it) {
    const auto grid = Grid::parse(*it, duration);
    if (!grid || it.key() != std::to_string(grid->width)) continue;
    if (!best || std::abs(grid->width - 320) < std::abs(best->width - 320)) best = grid;
  }
  if (best) part.previewIndex = best->index();
}

MovieTvResult<TitleTimeline> JellyfinClient::timeline(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                       const MovieTvTitle&, const MovieTvVersion& version,
                                                       Cancel cancel) const {
  TitleTimeline timeline;
  const auto deadline = Clock::now() + std::chrono::seconds(1);
  for (size_t i = 0; i < version.parts.size(); ++i) {
    if (cancel) return MovieTvError{Reason::Unreachable};
    const auto& part = version.parts[i];
    const double begin = streamPartSpan(version, i).begin;
    for (const auto& c : part.chapters) {
      if (timeline.chapters.size() == 256) break;
      timeline.chapters.push_back({begin + c.time, c.title});
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    if (ms <= 0 || !jellyfin::key(part.id)) continue;
    auto reply = jellyfin::previewBytes(server, origin, "/MediaSegments/" + part.id, cancel, ms);
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (const auto* error = std::get_if<MovieTvError>(&reply)) {
      if (error->reason == Reason::Refused) return *error;
      continue;
    }
    markers(timeline, part, begin, std::get<std::string>(reply));
  }
  return timeline;
}

MovieTvClient::Preview JellyfinClient::preview(const MovieTvPlay& play) const {
  if (!jellyfin::key(play.item) || !jellyfin::key(play.version)) return {};
  return [id = play.server, sheet = Sheet{}](const MovieTvServer& server, const MovieTvOrigin& origin,
                                            const MovieTvPart& part, int64_t ms, Cancel cancel) mutable
      -> MovieTvPreview::Result {
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (server.id != id || !jellyfin::key(part.id) || !jellyfin::key(part.sourceId) || ms < 0)
      return MovieTvError{Reason::InvalidAddress};
    if (!(part.duration > 0 && part.duration <= 365. * 86400) || part.previewIndex.empty()) return {};
    const auto duration = std::llround(part.duration * 1000);
    const auto grid = Grid::parse(json::parse(part.previewIndex, nullptr, false), duration);
    if (!grid || ms >= duration) return {};
    const auto& g = *grid;
    const int cell = std::min<int64_t>(ms / g.interval, g.count - 1);
    const int capacity = g.columns * g.rows;
    const int page = cell / capacity, slot = cell % capacity;
    const auto path = "/Videos/" + part.id + "/Trickplay/" + std::to_string(g.width) + "/" +
                      std::to_string(page) + ".jpg?mediaSourceId=" + part.sourceId;
    if (sheet.path != path || sheet.index != part.previewIndex) {
      auto reply = jellyfin::previewBytes(server, origin, path, cancel, 2000);
      if (cancel) return MovieTvError{Reason::Unreachable};
      if (auto* error = std::get_if<MovieTvError>(&reply)) {
        if (error->reason == Reason::InvalidReply || error->reason == Reason::PlaybackDenied) return {};
        return *error;
      }
      sheet = {};
      const int used = std::min(capacity, g.count - page * capacity);
      const int rows = (used + g.columns - 1) / g.columns;
      if (!sheet.image.decode(std::get<std::string>(reply), g.width * g.columns, g.height * g.rows, g.height * rows))
        return {};
      sheet.path = path;
      sheet.index = part.previewIndex;
    }
    if (cancel) return MovieTvError{Reason::Unreachable};
    Image image;
    image.width = g.width;
    image.height = g.height;
    image.beginMs = int64_t(cell) * g.interval;
    image.endMs = cell == g.count - 1 ? duration : image.beginMs + g.interval;
    if (!sheet.image.cell(slot % g.columns * g.width, slot / g.columns * g.height,
                          g.width, g.height, image.pixels)) return {};
    if (cancel) return MovieTvError{Reason::Unreachable};
    return image;
  };
}
