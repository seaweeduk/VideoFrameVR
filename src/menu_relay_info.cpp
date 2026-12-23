// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"

#include "menu_info.h"
#include "menu_player_tools.h"
#include "menu_stash.h"
#include "relay_info.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using namespace info;
constexpr double kChannelH = 120, kAvatarSize = 88;
constexpr double kTitleLine = 44;

// Addresses (including signed ones) belong only to the picture cache.
std::string display(const std::string& text) {
  if (text.find("://") != std::string::npos || text.find_first_not_of(" \t\r\n") == std::string::npos)
    return {};
  std::string line = text;
  for (char& c : line)
    if (c == '\n' || c == '\r') c = ' ';
  return line;
}

std::string streamFormat(const std::string& container) {
  // The demuxer may give several aliases. A Relay address needn't have
  // the extension of the selected source.
  if (container == "webm") return "WebM";
  if (container == "matroska,webm") return "MKV / WebM";
  if (container.find("mov,mp4") == 0) return "MP4 / MOV";
  if (container.find("hls,") == 0) return "HLS";
  if (container.find_first_of("/:?@") != std::string::npos) return {};
  return stripCodec(container);
}

std::string quality(const MenuView& view, const Strings& t) {
  const int lines = view.streamHeight > 0 ? view.streamHeight : view.videoHeight;
  if (lines <= 0) return {};
  int fps = static_cast<int>(std::lround(view.playback.fps));
  const auto& choices = view.streamQualities;
  if (choices && !choices->sources.empty()) {
    const auto& current = choices->choose(lines);
    if (current.lines == lines && current.fps > 0) fps = current.fps;
  }
  const auto label = std::to_string(lines) + "p" + (fps > 30 ? std::to_string(fps) : "");
  return stashJoined({label, view.streamBest && choices && choices->sources.size() > 1 ? t.bestQuality : ""});
}

}  // namespace

void Menu::Impl::RelayPages::layoutStream(Impl& m, double y) {
  const auto& t = m.text();
  InfoLayout::facts(m, y, Icon::Globe, t.info.stream,
                    {{t.format, streamFormat(m.view_.playback.media.container)},
                     {t.streamQuality, quality(m.view_, t)}});
}

double Menu::Impl::RelayPages::layoutInfo(Impl& m, double leftY) {
  const auto& v = m.view_;
  const auto& about = v.relayAbout;
  if (!about) {
    leaveInfo(m);
    return kBodyY;
  }
  const auto& card = about->card;
  const auto& t = m.text();
  const bool available = v.relay && about->available(v.relayStatus, *v.relayLists);
  InfoPictures art;
  if (available) art = infoPictures(m, card);
  else leaveInfo(m);
  layoutStream(m, leftY);

  auto part = [&](ListLook look, double x, double y, double w, double h) -> Button& {
    auto& b = m.buttons_.emplace_back();
    b.panel = kBrowser;
    b.part = PartKind::List;
    b.look = static_cast<int>(look);
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = h;
    b.radius = kit::kCorner;
    return b;
  };
  const auto icon = serviceIcon(about->source);
  const auto by = display(card.by);
  const auto note = display(card.note);
  const auto name = display(about->sourceName);
  const bool twitch = icon == Icon::Twitch;
  const bool category = twitch && v.live && !note.empty();
  const double duration = v.playback.duration > 0 ? v.playback.duration : card.length;
  const bool wide = !art.cover.empty();
  auto& heading = part(ListLook::Video, kRightX, kPagePad, kDetailsW, kBodyY - kPagePad - kit::kSpace);
  heading.icon = icon;
  heading.byline = name.empty() ? t.relay.section : name;
  heading.label = card.title == card.id ? "" : display(card.title);
  if (heading.label.empty()) heading.label = by.empty() ? heading.byline : by;
  if (!v.live)
    heading.detail = stashJoined({twitch ? t.info.pastBroadcast : "", note,
                                  duration > 0 ? formatTime(duration) : ""});
  else if (category && by.empty() && wide)
    heading.detail = note;
  heading.lines = m.wrappedLines(heading.label, kDetailsW, kit::kTitleSize, 2, true);
  if (heading.lines > 1) heading.h += kTitleLine;
  double y = heading.y + heading.h + kit::kSpace;
  if (wide) {
    part(ListLook::Video, kLeft, kPagePad, kCoverWidth, kCoverH).thumbPath = std::move(art.cover);
    if (by.empty()) return y;
  }

  // With no cover the channel itself fills that space. Only one button
  // can lead to the creator, including while a picture is on its way.
  auto& channel = wide ? part(ListLook::Channel, kRightX, y, kDetailsW, kChannelH)
                       : part(ListLook::Channel, kLeft, kPagePad, kCoverWidth, kCoverH);
  channel.bare = !wide;
  channel.radius = wide ? kit::kGroupCorner : kit::kCorner;
  channel.icon = icon;
  channel.thumbPath = std::move(art.avatar);
  channel.label = by.empty() ? (name.empty() ? t.relay.section : name) : by;
  if (category) channel.detail = note;
  else if (!by.empty()) channel.detail = t.info.channel;
  if (!by.empty() && v.relay && about->canVisitChannel(v.relayStatus, *v.relayLists)) {
    channel.tooltip = by;
    channel.action = [&m, about] {
      const auto& now = m.view_;
      if (m.page_ != Page::Info || now.relayAbout != about || !now.relay ||
          !about->canVisitChannel(now.relayStatus, *now.relayLists)) return MenuCommand{};
      relay::BrowseAction action{Action::PlayingCreator, now.relayLists->browse->visit, {}};
      action.playing = about;
      MenuCommand command{MenuCommand::BrowseRelay};
      command.browse = std::make_shared<const relay::BrowseAction>(std::move(action));
      show(m);
      return command;
    };
  }
  return wide ? y + kChannelH + kit::kSpace : y;
}

void Menu::Impl::RelayPages::drawInfoHeading(const Impl& m, cairo_t* cr, const Button& b) {
  const auto& pal = m.palette();
  const auto& text = pal.text;
  const auto& accent = pal.textAccent;
  const auto& dim = pal.textDim;
  const double y = b.y + b.h - 40, cy = y + 20;
  if (b.lines > 1) {
    const double ink[] = {text.r, text.g, text.b, text.a};
    m.drawTextLines(cr, b.label, b.x, b.y, b.w, kit::kTitleSize, 2, ink, false, y, true);
  } else {
    m.drawTextEnd(cr, b.label, b.x, b.y, b.w, kTitleLine, kit::kTitleSize, true, text.r, text.g, text.b);
  }
  const double size = b.icon == Icon::YouTube ? 34 : 30;
  const auto& icon = m.view_.relayAbout->icon;
  if (icon) m.drawImageIcon(cr, icon.get(), b.x + size / 2, cy, size);
  else m.drawIcon(cr, b.icon, b.x + size / 2, cy, size);
  double x = b.x + size + 10;
  const double w = std::min(b.w / 3, m.textWidth(b.byline, kit::kWellSize, true) + 2);
  m.drawTextEnd(cr, b.byline, x, y, w, 40, kit::kWellSize, true, accent.r, accent.g, accent.b);
  x += w + kit::kSpace;
  if (m.view_.live) {
    const bool ended = m.view_.liveBand.ended;
    const auto& label = ended ? m.text().liveEnded : m.text().live;
    const auto color = ended ? dim : hexColour(0xff7079);
    if (!ended) {
      cairo_new_sub_path(cr);
      cairo_arc(cr, x + strip::kLiveDot / 2, cy, strip::kLiveDot / 2, 0, 2 * M_PI);
      setColor(cr, pal.danger);
      cairo_fill(cr);
      x += strip::kLiveDot + strip::kLiveGap;
    }
    const double liveW = std::min(b.x + b.w - x, m.textWidth(label, kit::kWellSize, true) + 2);
    m.drawTextEnd(cr, label, x, y, liveW, 40, kit::kWellSize, true, color.r, color.g, color.b);
    x += liveW + kit::kSpace;
  }
  if (!b.detail.empty() && x < b.x + b.w)
    m.drawTextEnd(cr, b.detail, x, y, b.x + b.w - x, 40, kit::kWellSize, false, dim.r, dim.g, dim.b);
}

void Menu::Impl::RelayPages::drawInfoChannel(const Impl& m, cairo_t* cr, const Button& b) {
  const auto& pal = m.palette();
  const bool cover = b.bare;
  const double cx = b.x + b.w / 2, cy = b.y + b.h / 2;
  const double size = cover ? kCoverAvatar : kAvatarSize;
  const double ax = cover ? cx : b.x + 20 + size / 2;
  const double ay = cover ? b.y + 34 + size / 2 : cy;
  if (cover) {
    const auto tint = b.icon == Icon::Twitch ? hexColour(0xad80ff) : pal.textAccent;
    roundedRect(cr, b.x, b.y, b.w, b.h, b.radius);
    auto* fill = cairo_pattern_create_linear(0, b.y, 0, b.y + b.h);
    cairo_pattern_add_color_stop_rgba(fill, 0, tint.r, tint.g, tint.b, 0.23);
    cairo_pattern_add_color_stop_rgba(fill, 1, tint.r, tint.g, tint.b, 0.05);
    cairo_set_source(cr, fill);
    cairo_fill(cr);
    cairo_pattern_destroy(fill);
    cairo_arc(cr, ax, ay, size / 2 + 5, 0, 2 * M_PI);
    setColor(cr, tint);
    cairo_fill(cr);
  }
  if (!b.thumbPath.empty()) {
    m.drawThumbnail(cr, b.thumbPath, ax - size / 2, ay - size / 2, size, size, size / 2);
  } else {
    cairo_arc(cr, ax, ay, size / 2, 0, 2 * M_PI);
    setColor(cr, pal.panel);
    cairo_fill(cr);
    const auto& icon = m.view_.relayAbout->icon;
    if (cover && icon) m.drawImageIcon(cr, icon.get(), ax, ay, size * 0.68);
    else m.drawIcon(cr, cover ? b.icon : Icon::People, ax, ay, size * 0.56,
                    pal.textDim.r, pal.textDim.g, pal.textDim.b);
  }
  const double x = cover ? b.x + kit::kSpaceEdge : ax + size / 2 + 22;
  const double w = cover ? b.w - 2 * kit::kSpaceEdge : b.x + b.w - x - 72;
  const double y = cover ? ay + size / 2 + 8 : cy - 42;
  m.drawText(cr, b.label, x, y, w, 48, cover ? 36 : 30, true, cover,
             pal.text.r, pal.text.g, pal.text.b);
  const double detailY = y + (cover ? 58 : 46);
  const double detailW = std::min(w - (b.action ? 32 : 0), m.textWidth(b.detail, kit::kWellSize, false) + 2);
  const double detailX = cover ? cx - (detailW + (b.action ? 32 : 0)) / 2 : x;
  const auto& dim = pal.textDim;
  m.drawTextEnd(cr, b.detail, detailX, detailY, detailW, 38, kit::kWellSize, false, dim.r, dim.g, dim.b);
  if (b.action) {
    const auto& c = cover ? dim : pal.textAccent;
    m.drawIcon(cr, Icon::Chevron, cover ? detailX + detailW + 16 : b.x + b.w - 34,
               cover ? detailY + 19 : cy, 22, c.r, c.g, c.b);
  }
}
