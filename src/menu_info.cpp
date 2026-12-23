#include "menu_parts.h"
#include "menu_style.h"

#include "location.h"
#include "menu_stash.h"
#include "menu_stash_covers.h"
#include "stash.h"
#include "stash_stream.h"
#include "thumbnailer.h"

#include <cctype>

namespace {

using namespace info;
constexpr double kCoverH = kCoverWidth * 9 / 16;
constexpr double kDetailsW = kRight - kRightX;

std::string upper(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}

std::string bitrate(double bits) {
  if (!(bits > 0)) return {};
  return bits >= 1e6 ? stashPrinted("%.1f Mb/s", bits / 1e6) : stashPrinted("%.0f kb/s", bits / 1e3);
}

std::string containerName(const std::string& format, const std::string& name) {
  // A shared demuxer can report a list of aliases. Only choose a specific
  // one when the file extension agrees with it.
  const auto dot = name.rfind('.');
  const std::string ext = dot == std::string::npos ? "" : upper(name.substr(dot + 1));
  if (format == "mkv" || format == "matroska,webm") return ext == "WEBM" ? "WebM" : "MKV";
  if (format.find(',') == std::string::npos) return upper(format);
  if (("," + upper(format) + ",").find("," + ext + ",") != std::string::npos) return ext;
  return format.find("mov,mp4") == 0 ? "MP4 / MOV" : "";
}

std::string pictureFormat(const MenuView& v) {
  const auto& p = v.playback;
  const auto& fmt = v.hwPixelFormat.empty() ? p.pixelFormat : v.hwPixelFormat;
  std::string depth;
  if (fmt == "nv12" || fmt == "yuv420p" || fmt == "yuv444p" || fmt == "yuv422p") depth = "8-bit";
  else if (fmt.find("p10") != std::string::npos || fmt.find("p010") == 0) depth = "10-bit";
  else if (fmt.find("p12") != std::string::npos || fmt.find("p012") == 0) depth = "12-bit";
  const auto& trc = p.media.transfer;
  const char* range = trc == "pq" ? "HDR · PQ" : trc == "hlg" ? "HDR · HLG"
                      : trc == "bt.1886" || trc == "srgb" ? "SDR" : "";
  return stashJoined({upper(p.videoCodec), depth, range});
}

std::string layoutName(const PlaybackState& p, const Strings& t) {
  const std::string& layout = p.media.channels;
  if (layout == "stereo") return t.info.stereo;
  if (layout == "mono") return t.info.mono;
  if (layout.empty() || layout.find("unknown") != std::string::npos)
    return p.audioChannels > 0 ? stashPrinted(t.info.channels, p.audioChannels) : "";
  const auto suffix = layout.find('(');
  return suffix == std::string::npos ? layout : layout.substr(0, suffix) + " " + layout.substr(suffix);
}

}  // namespace

std::string audioFormat(const PlaybackState& p, const Track& track, const Strings& t) {
  std::string codec = upper(p.audioCodec.empty() ? track.codec : p.audioCodec);
  if (codec == "DTS" && track.profile.find("DTS-") == 0) codec = track.profile;
  const int hz = p.media.sampleRate;
  return stashJoined({codec, layoutName(p, t), hz > 0 ? stashPrinted("%.4g kHz", hz / 1000.0) : ""});
}

namespace {

// Use the selected tracks, including when there's just one and no track picker.
struct Details {
  std::string resolution, picture, projection, videoRate, decoder;
  std::string audio, audioName, audioRate, spatial, subtitles;
  Lamp spatialLamp = Lamp::None;

  Details(const MenuView& v, const Strings& t) {
    const PlaybackState& p = v.playback;
    if (v.videoWidth > 0 && v.videoHeight > 0)
      resolution = stashJoined({std::to_string(v.videoWidth) + " × " + std::to_string(v.videoHeight),
                                p.fps > 0 ? stashPrinted("%.5g fps", p.fps) : ""});
    picture = pictureFormat(v);
    const auto stereo = v.format.stereo;
    projection = stashJoined({t.projections[static_cast<int>(v.format.projection)],
                              stereo == StereoLayout::Mono ? t.stash.flat : t.stereo[static_cast<int>(stereo)]});
    if (!v.decoder.empty() && v.decoder != "unknown" && !p.videoCodec.empty())
      decoder = v.decoder == "no" ? t.info.software : stashJoined({t.info.hardware, upper(v.decoder)});
    for (const auto& track : p.tracks) {
      if (track.type == "sub" && subtitles.empty()) subtitles = t.off;
      if (!track.selected) continue;
      if (track.type == "video") videoRate = bitrate(track.bitrate);
      if (track.type == "audio") {
        audio = audioFormat(p, track, t);
        audioName = track.title.empty() && !track.lang.empty() ? upper(track.lang) : trackName(track, t);
        audioRate = bitrate(track.bitrate);
      }
      if (track.type == "sub")
        subtitles = stashJoined({trackName(track, t),
                                 track.codec == "hdmv_pgs_subtitle" ? "PGS" : upper(track.codec)});
    }
    if (audioName.empty()) audioName = t.noAudio;
    else if (v.format.projection != Projection::Flat) spatial = t.info.spatialVr;
    else if (v.spatialBypassed || !v.spatialAudio) spatial = t.info.unavailable;
    else if (!*v.spatialAudio) spatial = t.off;
    else if (v.spatialActive) {
      spatial = t.info.active;
      spatialLamp = Lamp::Ok;
    } else spatial = t.on;
  }
};

}  // namespace

// The cover, rating and file stay in one place. A matched scene takes the
// right column, so its video and audio summaries move under the cover.
struct Menu::Impl::InfoLayout {
  Impl& m;
  const MenuView& v;
  const Strings& t;
  const Details& data;

  double history() {
    double y = kPagePad + kCoverH + kit::kSpace;
    if (!m.library_ || !m.library_->available() || v.recordless || (v.streaming && !m.current_.id))
      return y;
    const auto& r = m.current_;
    const auto& s = t.stashScene;
    const double label = std::min(300.0, m.textWidth(s.yourRating, kHintSize, false) + kit::kSpace);
    m.addLabel(kLeft, y, label, 56, s.yourRating, kHintSize, true);
    Button stars = m.ratingButton(v.currentFile, r.rating, kBrowser, kLeft + label + kRatingLeadW, y, 50, 56);
    if (v.streaming) stars.ratingVideo = r.id;
    m.buttons_.push_back(stars);
    std::string plays = r.playCount ? stashPrinted(s.played, r.playCount) : s.notPlayed;
    if (r.playCount && r.lastPlayedAt > 0)
      plays = stashJoined({plays, stashPrinted(s.lastPlayed, stashAgo(r.lastPlayedAt))});
    m.addLabel(kLeft, y + 56, kCoverWidth, 34, plays, kit::kWellSize, true);
    return y + 90 + kit::kSpace;
  }

  void summary(double y, Icon icon, const char* title, const std::string& main,
               const std::string& detail) {
    m.groups_.push_back({kLeft, y, kCoverWidth, 120, title, 44, icon});
    const double x = kLeft + kit::kTextInset, w = kCoverWidth - 2 * kit::kTextInset;
    m.addLabel(x, y + 42, w, 34, main, kit::kWellSize);
    Button& line = m.addLabel(x, y + 76, w, 32, detail, kHintSize, true);
    if (icon == Icon::Audio) line.lamp = static_cast<int>(data.spatialLamp);
  }

  void left(bool matched) {
    double y = history();
    if (matched) {
      summary(y, Icon::Video, t.info.video, stashJoined({data.resolution, data.videoRate}),
              stashJoined({data.picture, data.projection}));
      if (m.keyboard_.shown) return;
      summary(y + 132, Icon::Audio, t.sound.group,
              stashJoined({data.audio.empty() ? data.audioName : data.audio, data.audioRate}),
              data.spatial.empty() ? "" : stashJoined({t.sound.spatialAudio, data.spatial}));
      y += 264;
    }
    const auto& p = v.playback;
    const int64_t bytes = v.streaming ? 0 : std::max<int64_t>(0, p.media.bytes);
    const auto& path = v.currentFile;
    const bool link = isLink(path) && !isMovieTvItem(path);
    const auto file = stashJoined({containerName(p.media.container, link ? linkFileName(path) : path),
                                   p.duration > 0 ? formatTime(p.duration) : "", sizeText(bytes)});
    if (link && file.empty()) return;
    const bool rate = !matched && bytes && p.duration > 0;
    const double inset = kit::kTextInset, w = kCoverWidth - 2 * inset;
    const double h = link ? 92 : matched ? 144 : rate ? 210 : 174;
    m.groups_.push_back({kLeft, y, kCoverWidth, h, t.info.file, 44, Icon::Storage});
    m.addLabel(kLeft + inset, y + 42, w, 34, file, kit::kWellSize);
    if (link) return;  // the title already shows the safe name
    if (rate) {
      m.addLabel(kLeft + inset, y + 78, w, 34,
                 stashJoined({t.info.totalBitrate, bitrate(8.0 * bytes / p.duration)}), kHintSize, true);
    }
    const std::string location = isMovieTvItem(path) ? linkFileName(path)
                                 : isStashScene(path) ? t.stashScene.fromStash : path;
    m.addLabel(kLeft + inset, y + (matched ? 76 : h - 88), w, 0, location, kHintSize, true, 2);
    if (!v.streaming) m.addOfflineBox(path, kLeft, kOfflineY, kCoverWidth, kOfflineH);
  }

  void tracks() {
    double y = kPagePad + kit::kPageHeaderH + kit::kSpace;
    struct Row {
      const char* name;
      const std::string& value;
      Lamp lamp = Lamp::None;
    };
    auto section = [&](Icon icon, const char* title, std::initializer_list<Row> rows) {
      const double top = y;
      const double x = kRightX + kit::kTextInset;
      const double label = 270;
      y += kit::kGroupTitle;
      for (const auto& [name, value, lamp] : rows) {
        if (value.empty()) continue;
        m.addLabel(x, y, label - kit::kSpace, kit::kRowH, name, kit::kWellSize, true);
        Button& line = m.addLabel(x + label, y, kDetailsW - label - 2 * kit::kTextInset,
                                  kit::kRowH, value, kit::kRowSize);
        line.lamp = static_cast<int>(lamp);
        y += kit::kRowH;
      }
      y += kit::kSpace;
      m.groups_.push_back({kRightX, top, kDetailsW, y - top, title, kit::kGroupTitle, icon});
      y += kit::kSpace;
    };
    section(Icon::Video, t.info.video,
            {{t.stash.resolution, data.resolution}, {t.format, data.picture},
             {t.info.bitrate, data.videoRate}, {t.info.projection, data.projection},
             {t.info.decoding, data.decoder}});
    section(Icon::Audio, t.sound.group,
            {{t.track, data.audioName}, {t.format, data.audio}, {t.info.bitrate, data.audioRate},
              {t.sound.spatialAudio, data.spatial, data.spatialLamp}});
    if (!data.subtitles.empty()) section(Icon::Subtitles, t.subtitles, {{t.track, data.subtitles}});
  }
};

void Menu::Impl::layoutInfo() {
  list_.top = kPagePad;
  list_.bottom = kListBottom;
  pageScrollMax_ = 0;
  const auto& path = view_.currentFile;
  const bool matched = stash_ && StashPages::layoutSceneDetails(*this);
  if (path.empty() || view_.photo) {
    addLabel(kLeft, kPagePad, kCoverWidth, kit::kPageHeaderH, text().noVideo, kit::kRowSize, true);
    return;
  }
  const Details data(view_, text());
  InfoLayout page{*this, view_, text(), data};
  page.left(matched);
  if (matched) return;
  if (thumbnailer_ && view_.thumbnails && !view_.streaming)
    thumbnailer_->want({path}, stashPixels(kCoverWidth));
  page.tracks();
}

void Menu::Impl::drawInfo(cairo_t* cr) {
  const auto& path = view_.currentFile;
  if (path.empty() || view_.photo) return;
  drawGroups(cr);
  const bool scene = side_.w > 0;
  const bool frame = view_.thumbnails && thumbnailer_ && thumbnailer_->find(path);
  if (view_.streaming || (!scene && !frame)) {
    groupFrame(cr, kLeft, kPagePad, kCoverWidth, kCoverH);
    const auto& c = palette().textDim;
    drawIcon(cr, view_.streaming ? Icon::Globe : Icon::Video, kLeft + kCoverWidth / 2,
             kPagePad + kCoverH / 2, 80, c.r, c.g, c.b);
  } else {
    drawThumbnail(cr, path, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
  }
  if (scene) return;  // the scene supplies its own title
  const std::string title = isLink(path) && !isMovieTvItem(path) ? linkTitle(path) : !view_.playback.title.empty()
                                  ? view_.playback.title : path.substr(path.rfind('/') + 1);
  const auto& c = palette().text;
  drawText(cr, title, kRightX, kPagePad, kDetailsW, kit::kPageHeaderH, kit::kTitleSize, true, false,
           c.r, c.g, c.b);
}

void Menu::Impl::updateInfo(const MenuView& view) {
  auto shown = [](const MenuView& v) {
    const auto& p = v.playback.media;
    return std::tie(p.bytes, p.container, p.transfer, v.hwPixelFormat, v.decoder, v.spatialActive);
  };
  if (shown(view) != shown(view_) || (library_ && library_->generation() != currentGeneration_))
    browserChanged();
}
