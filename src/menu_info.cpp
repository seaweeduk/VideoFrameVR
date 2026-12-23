// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_info.h"

#include "location.h"
#include "menu_movietv.h"
#include "menu_relay.h"
#include "menu_stash.h"
#include "menu_stash_covers.h"
#include "remote.h"
#include "stash.h"
#include "stash_stream.h"
#include "thumbnailer.h"

namespace {

using namespace info;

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
  if (fmt == "nv12" || fmt == "yuv420p" || fmt == "yuv444p" || fmt == "yuv422p")
    depth = "8-bit";
  else if (fmt.find("p10") != std::string::npos || fmt.find("p010") == 0)
    depth = "10-bit";
  else if (fmt.find("p12") != std::string::npos || fmt.find("p012") == 0)
    depth = "12-bit";
  const auto& trc = p.media.transfer;
  const char* range = trc == "pq"                         ? "HDR · PQ"
                      : trc == "hlg"                      ? "HDR · HLG"
                      : trc == "bt.1886" || trc == "srgb" ? "SDR"
                                                          : "";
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

// Use the selected tracks, including when there's just one and no track picker.
PlayingDetails::PlayingDetails(const MenuView& v, const Strings& t) {
  const PlaybackState& p = v.playback;
  if (v.videoWidth > 0 && v.videoHeight > 0)
    resolution = std::to_string(v.videoWidth) + " × " + std::to_string(v.videoHeight);
  if (p.fps > 0) fps = stashPrinted("%.5g fps", p.fps);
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
      subtitles =
          stashJoined({trackName(track, t), track.codec == "hdmv_pgs_subtitle" ? "PGS" : upper(track.codec)});
  }
  if (audioName.empty())
    audioName = t.noAudio;
  else if (v.format.projection != Projection::Flat)
    spatial = t.info.spatialVr;
  else if (v.spatialBypassed || !v.spatialAudio)
    spatial = t.info.unavailable;
  else if (!*v.spatialAudio)
    spatial = t.off;
  else if (v.spatialActive) {
    spatial = t.info.active;
    spatialLamp = Lamp::Ok;
  } else
    spatial = t.on;
}

double Menu::Impl::InfoLayout::history() {
  double y = kPagePad + kCoverH + kit::kSpace;
  if (v.timeline && v.timeline->exclusiveAccess) {
    constexpr auto category = SponsorCategory::ExclusiveAccess;
    auto& label = m.addLabel(kLeft, y, kCoverWidth, kit::kRowH, t.sponsorBlock.category(category), kit::kRowSize);
    label.swatchColour = sponsorCategory(category).color;
    label.on = true;
    y += kit::kRowH + kit::kSpaceTight;
  }
  if (v.live || !m.library_ || !m.library_->available() || v.recordless || (v.streaming && !m.current_.id))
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

void Menu::Impl::InfoLayout::summary(double y, Icon icon, const char* title, const std::string& main,
                                     const std::string& detail) {
  m.groups_.push_back({kLeft, y, kCoverWidth, 120, title, 44, icon});
  const double x = kLeft + kit::kTextInset, w = kCoverWidth - 2 * kit::kTextInset;
  m.addLabel(x, y + 42, w, 34, main, kit::kWellSize);
  Button& line = m.addLabel(x, y + 76, w, 32, detail, kHintSize, true);
  if (icon == Icon::Audio) line.lamp = static_cast<int>(data.spatialLamp);
}

double Menu::Impl::InfoLayout::summaries(double y) {
  summary(y, Icon::Video, t.info.video, stashJoined({data.resolution, data.fps, data.videoRate}),
          stashJoined({data.picture, data.projection}));
  if (m.keyboard_.shown) return y + 132;
  summary(y + 132, Icon::Audio, t.sound.group,
          stashJoined({data.audio.empty() ? data.audioName : data.audio, data.audioRate}),
          data.spatial.empty() ? "" : stashJoined({t.sound.spatialAudio, data.spatial}));
  return y + 264;
}

void Menu::Impl::InfoLayout::facts(Impl& m, double y, Icon icon, const char* title,
                                   std::initializer_list<std::pair<const char*, std::string>> rows) {
  constexpr double x = kLeft + kit::kTextInset, w = kCoverWidth - 2 * kit::kTextInset;
  double label = 156;
  for (const auto& [key, value] : rows)
    if (!value.empty()) label = std::max(label, m.textWidth(key, kit::kWellSize, false) + kit::kSpace);
  label = std::min(label, w / 2);
  double top = y + kit::kGroupTitle;
  for (const auto& [key, value] : rows) {
    if (value.empty()) continue;
    m.addLabel(x, top, label - kit::kSpace, 40, key, kit::kWellSize, true);
    const bool wrap = m.textWidth(value, kit::kWellSize, false) > w - label;
    m.addLabel(x + label, top + (wrap ? 4 : 0), w - label, 40, value, kit::kWellSize, false, wrap ? 2 : 1);
    top += wrap ? 72 : 40;
  }
  if (top > y + kit::kGroupTitle)
    m.groups_.push_back({kLeft, y, kCoverWidth, top + kit::kSpace - y, title, kit::kGroupTitle, icon});
}

void Menu::Impl::InfoLayout::file(double y, bool scene) {
  if (scene && m.keyboard_.shown) return;
  const auto& p = v.playback;
  const int64_t bytes = v.streaming ? 0 : std::max<int64_t>(0, p.media.bytes);
  const auto& path = v.currentFile;
  const auto format = containerName(p.media.container, isLink(path) ? linkFileName(path) : path);
  const std::string location = isMovieTvItem(path)  ? linkFileName(path)
                               : isLink(path)       ? ""
                               : isStashScene(path) ? t.stashScene.fromStash
                                                    : path;
  if (scene) {
    const auto file = stashJoined({format, p.duration > 0 ? formatTime(p.duration) : "", sizeText(bytes)});
    const double x = kLeft + kit::kTextInset, w = kCoverWidth - 2 * kit::kTextInset;
    m.groups_.push_back({kLeft, y, kCoverWidth, 144, t.info.file, 44, Icon::Storage});
    m.addLabel(x, y + 42, w, 34, file, kit::kWellSize);
    m.addLabel(x, y + 76, w, 0, location, kHintSize, true, 2);
  } else if (!isLink(path) || isMovieTvItem(path)) {
    facts(m, y, Icon::Storage, t.info.file,
          {{t.format, stashJoined({format, sizeText(bytes)})},
           {t.info.totalBitrate, bytes && p.duration > 0 ? bitrate(8.0 * bytes / p.duration) : ""},
           {t.info.fileName, location}});
  }
  if (!v.streaming) m.addOfflineBox(path, kLeft, kOfflineY, kCoverWidth, kOfflineH);
}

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
  if (!info_) info_ = std::make_unique<InfoMenu>();
  InfoLayout page{*this, view_, text(), *info_};
  if (matched) {
    info_->cover = InfoMenu::Cover::Scene;
    page.file(page.summaries(page.history()), true);
    return;
  }
  info_->cover = InfoMenu::Cover::Source;
  if (view_.movieAbout) return page.movie(*view_.movieAbout);
  if (view_.relayAbout) return page.tracks(RelayPages::layoutInfo(*this, page.history()));
  info_->cover = InfoMenu::Cover::File;
  page.file(page.history(), false);
  if (thumbnailer_ && view_.thumbnails && !view_.streaming) thumbnailer_->want({path}, stashPixels(kCoverWidth));
  page.tracks(kBodyY);
}

void Menu::Impl::drawInfo(cairo_t* cr) {
  const auto& path = view_.currentFile;
  if (path.empty() || view_.photo) return;
  drawGroups(cr);
  if (!info_) return;
  if (info_->cover == InfoMenu::Cover::Source) {
    if (view_.movieAbout) InfoLayout::drawMovie(*this, cr, *view_.movieAbout);
    return;
  }
  if (info_->cover == InfoMenu::Cover::Scene) {
    drawThumbnail(cr, path, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
    return;
  }
  const bool link = isLink(path);
  const auto& t = text().info;
  const auto& p = view_.playback;
  const auto name = link ? linkTitle(path) : path.substr(path.rfind('/') + 1);
  const auto title = link || p.title.empty() ? name : p.title;
  const auto& c = palette().text;
  const auto& dim = palette().textDim;
  const auto& accent = palette().textAccent;
  drawText(cr, title, kRightX, kPagePad, kDetailsW, kit::kPageHeaderH, kit::kTitleSize, true, false, c.r, c.g, c.b);
  const char* source = link ? t.directLink : remote::isRemote(path) ? t.networkFile : t.localFile;
  const double lead = textWidth(source, kit::kWellSize, true) + kit::kSpace;
  drawText(cr, source, kRightX, kPagePad + kit::kPageHeaderH, lead, 40, kit::kWellSize, true, false, accent.r,
           accent.g, accent.b);
  const auto length = !view_.live && p.duration > 0 ? formatTime(p.duration) : "";
  drawText(cr, length, kRightX + lead, kPagePad + kit::kPageHeaderH, kDetailsW - lead, 40, kit::kWellSize, false,
           false, dim.r, dim.g, dim.b);
  if (!view_.streaming && view_.thumbnails && thumbnailer_ && thumbnailer_->find(path)) {
    drawThumbnail(cr, path, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
    return;
  }
  groupFrame(cr, kLeft, kPagePad, kCoverWidth, kCoverH);
  const double x = kLeft + kit::kSpaceWide, w = kCoverWidth - 2 * kit::kSpaceWide;
  const double y = kPagePad + kCoverH / 2 - 26;
  const auto folder = link ? source : isStashScene(path) ? text().stashScene.fromStash : parentFolder(path);
  drawIcon(cr, link ? Icon::Globe : Icon::Folder, x + 13, y - 24, 26, dim.r, dim.g, dim.b);
  drawText(cr, folder, x + 40, y - 44, w - 40, 40, kit::kWellSize, false, false, dim.r, dim.g, dim.b);
  drawText(cr, link ? linkHost(path) : name, x, y, w, 52, kit::kTitleSize, true, false, c.r, c.g, c.b);
  const auto facts =
      stashJoined({containerName(p.media.container, name), view_.streaming ? "" : sizeText(p.media.bytes), length});
  drawText(cr, facts, x, y + 56, w, 40, kit::kWellSize, false, false, dim.r, dim.g, dim.b);
}

void Menu::Impl::leaveInfo() {
  RelayPages::leaveInfo(*this);
  if (stashMenu_) StashPages::leaveSceneDetails(*this);
  MovieTvPages::leaveInfo(*this);
}

void Menu::Impl::updateInfo(const MenuView& view) {
  if (view_.relayAbout && !view.relayAbout) RelayPages::leaveInfo(*this);
  if (view.relayAbout != view_.relayAbout ||
      (view.relayAbout && (*view.relayLists != *view_.relayLists || view.liveBand.ended != view_.liveBand.ended)))
    browserChanged();
  auto shown = [](const MenuView& v) {
    const auto& p = v.playback.media;
    return std::tie(p.bytes, p.container, p.transfer, v.hwPixelFormat, v.decoder, v.spatialActive, v.movieAbout);
  };
  if (view_.movieAbout && !view.movieAbout) MovieTvPages::leaveInfo(*this);
  if (view.movieAbout && view.movieTv->revision != view_.movieTv->revision) browserChanged();
  if (shown(view) != shown(view_) || (library_ && library_->generation() != currentGeneration_)) browserChanged();
}
