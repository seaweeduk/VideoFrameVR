// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_info.h"

#include "menu_movietv_settings.h"
#include "menu_stash.h"
#include "stream_provider.h"

#include <algorithm>

namespace {
using namespace info;
constexpr double kLabel = 270;

struct Original {
  std::string resolution, video, audio;

  Original(const MovieTvVersion& version, const MenuView& v, const Strings& t) {
    const MovieTvPart* part =
        version.parts.empty() ? nullptr : &version.parts[streamPart(version, v.playback.position)];
    const int width = part && part->width ? part->width : version.width;
    const int height = part && part->height ? part->height : version.height;
    if (width && height) resolution = std::to_string(width) + " × " + std::to_string(height);
    const MovieTvTrack* picture = nullptr;
    const MovieTvTrack* sound = nullptr;
    const auto& selected = v.stream->selected.audio;
    if (part) {
      for (const auto& track : part->tracks) {
        if (track.type == MovieTvTrack::Type::Video && !picture) picture = &track;
        if (track.type == MovieTvTrack::Type::Audio &&
            (selected ? track.id == *selected : (!sound || track.selected)))
          sound = &track;
      }
    }
    video = upper(picture && !picture->codec.empty() ? picture->codec : version.video);
    if (picture) {
      const auto& transfer = picture->transfer;
      video = stashJoined({video, picture->bitDepth ? std::to_string(picture->bitDepth) + "-bit" : "",
                           transfer == "smpte2084" || transfer == "pq"       ? "HDR · PQ"
                           : transfer == "arib-std-b67" || transfer == "hlg" ? "HDR · HLG"
                                                                             : ""});
    }
    const int channels = sound && sound->channels ? sound->channels : version.channels;
    audio = stashJoined({upper(sound && !sound->codec.empty() ? sound->codec : version.audio),
                         channels > 0 ? stashPrinted(t.info.channels, channels) : ""});
  }
};
}  // namespace

double Menu::Impl::InfoLayout::comparison(double y, const MovieTvVersion& original) {
  const Original source(original, v, t);
  const double x = kRightX + kit::kTextInset;
  const double w = (kDetailsW - 2 * kit::kTextInset - kLabel) / 2;
  constexpr double height = 48;
  const double top = y;
  auto row = [&](const std::string& name, const std::string& before, const std::string& now) {
    if (before.empty() && now.empty()) return;
    m.addLabel(x, y, kLabel - kit::kSpace, height, name, kit::kWellSize, true);
    m.addLabel(x + kLabel, y, w - kit::kSpace, height, before, kit::kWellSize);
    m.addLabel(x + kLabel + w, y, w, height, now, kit::kWellSize);
    y += height;
  };
  row({}, t.info.original, t.info.playing);
  row(t.stash.resolution, source.resolution, data.resolution);
  row(t.info.video, source.video, data.picture);
  row(t.sound.group, source.audio, data.audio);
  m.groups_.push_back({kRightX, top, kDetailsW, y - top, {}, 0});
  return y + kit::kSpace;
}

// Leave room for the channel card or the original-file comparison. The tallest
// case has both bitrates, a spatial audio status and a subtitle track.
void Menu::Impl::InfoLayout::tracks(double y, const MovieTvVersion* original) {
  const auto* output = v.stream && v.stream->playing ? &*v.stream->playing : nullptr;
  const bool compare = original && output && output->mode != StreamMode::DirectPlay;
  if (compare) y = comparison(y, *original);
  const auto delivery = output ? streamOutputText({output->mode}) : std::string();
  const auto resolution = stashJoined({data.resolution, data.fps});
  struct Row {
    const char* name;
    const std::string& value;
    Lamp lamp = Lamp::None;
  };
  const double rowH = compare ? 44 : y > kBodyY ? 46 : kit::kRowH;
  auto section = [&](Icon icon, const char* title, std::initializer_list<Row> rows) {
    const double top = y;
    const double x = kRightX + kit::kTextInset;
    y += kit::kGroupTitle;
    for (const auto& [name, value, lamp] : rows) {
      if (value.empty()) continue;
      m.addLabel(x, y, kLabel - kit::kSpace, rowH, name, kit::kWellSize, true);
      auto& line = m.addLabel(x + kLabel, y, kDetailsW - kLabel - 2 * kit::kTextInset, rowH, value, kit::kRowSize);
      line.lamp = static_cast<int>(lamp);
      y += rowH;
    }
    y += kit::kSpaceTight;
    m.groups_.push_back({kRightX, top, kDetailsW, y - top, title, kit::kGroupTitle, icon});
    y += kit::kSpace;
  };
  const std::string empty;
  section(Icon::Video, t.info.video,
          {{t.info.delivery, delivery},
           {compare ? t.stash.frameRate : t.stash.resolution, compare ? data.fps : resolution},
           {t.format, compare ? empty : data.picture},
           {t.info.bitrate, data.videoRate},
           {t.info.projection, data.projection},
           {t.info.decoding, data.decoder}});
  section(Icon::Audio, t.sound.group,
          {{t.track, data.audioName},
           {t.format, compare ? empty : data.audio},
           {t.info.bitrate, data.audioRate},
           {t.sound.spatialAudio, data.spatial, data.spatialLamp}});
  if (!data.subtitles.empty()) section(Icon::Subtitles, t.subtitles, {{t.track, data.subtitles}});
}
