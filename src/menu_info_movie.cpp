// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_info.h"

#include "menu_movietv.h"
#include "menu_movietv_settings.h"
#include "menu_stash.h"
#include "movietv_playback.h"
#include "stream_provider.h"

#include <algorithm>
#include <climits>

namespace {
using namespace info;

const MovieTvService* service(const MenuView& v, const MovieTvAbout& about) {
  for (const auto& entry : v.movieTv->services)
    if (entry.id == about.service) return &entry;
  return nullptr;
}

std::string titleFacts(const MovieTvTitle& title, const MovieTvVersion* version) {
  const auto& item = title.item;
  const double duration = version && version->duration > 0 ? version->duration : item.duration;
  std::string line;
  if (item.type == MovieTvItem::Type::Episode) {
    line = stashJoined(
        {item.showTitle, item.episode ? stashPrinted("S%d E%d", item.season, item.episode) : "", item.date});
  } else if (item.year)
    line = std::to_string(item.year);
  return stashJoined({line, duration > 0 ? formatTime(duration) : ""});
}

}  // namespace

void Menu::Impl::InfoLayout::drawMovie(Impl& m, cairo_t* cr, const MovieTvAbout& about) {
  MovieTvPages::drawInfoArt(m, cr);
  if (m.info_->page == InfoMenu::Page::Overview) MovieTvPages::drawInfoPortraits(m, cr);
  const auto& title = about.title;
  const auto& colors = m.palette();
  auto text = [&](const std::string& label, double x, double w, const Rgba& ink, bool bold = false) {
    m.drawText(cr, label, x, kPagePad + kit::kPageHeaderH, w, 40, kit::kWellSize, bold, false, ink.r, ink.g, ink.b);
  };
  const auto& name = title.item.title.empty() ? m.view_.playback.title : title.item.title;
  const auto& c = colors.text;
  m.drawText(cr, name, kRightX, kPagePad, kDetailsW, kit::kPageHeaderH, kit::kTitleSize, true, false, c.r, c.g,
             c.b);
  const auto* entry = service(m.view_, about);
  const auto& source = entry ? entry->name : about.service;
  const double x = kRightX + 40;
  const Icon icon = about.service == "plex"       ? Icon::Plex
                    : about.service == "jellyfin" ? Icon::Jellyfin
                    : about.service == "emby"     ? Icon::Emby
                                                  : Icon::Video;
  m.drawIcon(cr, icon, kRightX + 16, kPagePad + kit::kPageHeaderH + 20, 32);
  const double lead = m.textWidth(source, kit::kWellSize, true) + kit::kSpace;
  text(source, x, lead, colors.textAccent, true);
  double right = kRight;
  const auto& labels = m.text().movieTv;
  auto score = [&](const char* label, std::optional<double> value) {
    if (!value) return;
    const auto line = stashPrinted("%s  %.1f/10", label, *value);
    const auto w = m.textWidth(line, kit::kWellSize, false) + 4;
    if (right - w < x + lead + 320) return;
    text(line, right - w, w, colors.textDim);
    right -= w + kit::kSpaceEdge;
  };
  score(labels.audience, title.audience);
  score(labels.critics, title.critics);
  if (!title.ageRating.empty()) {
    const double w = std::min(140., m.textWidth(title.ageRating, kit::kWellSize, false) + 20);
    const double y = kPagePad + kit::kPageHeaderH + 3;
    groupFrame(cr, right - w, y, w, 34);
    text(title.ageRating, right - w + 10, w - 18, colors.textDim);
    right -= w + kit::kSpace;
  }
  text(titleFacts(title, title.version(about.versionId)), x + lead, right - x - lead, colors.textDim);
}

double Menu::Impl::InfoLayout::movieHistory(const MovieTvAbout& about, bool connected) {
  double y = kPagePad + kCoverH + kit::kSpace;
  const auto* entry = service(v, about);
  const auto& item = about.title.item;
  if (connected && !about.offlineOnly && !item.id.empty() && entry && entry->abilities.ratings) {
    const char* label = t.movieTv.yourRating;
    const double lead = std::min(300., m.textWidth(label, kHintSize, false) + kit::kSpace);
    m.addLabel(kLeft, y, lead, 56, label, kHintSize, true);
    auto stars = m.ratingButton(v.currentFile, state.rating, kBrowser, kLeft + lead + kRatingLeadW, y, 50, 56);
    // The browser can be visiting another account by the time the stars are released.
    stars.ratingCommand = [](Impl& menu, const std::string& path, float stars) -> MenuCommand {
      const auto& about = menu.view_.movieAbout;
      if (!about || path != menu.view_.currentFile || !MovieTvPages::infoConnected(menu)) return {};
      MenuCommand command{MenuCommand::RateMovieTv, stars};
      command.movie = std::make_shared<MovieTvPlay>(MovieTvPlay{about->serverId, about->title.item.id});
      return command;
    };
    m.buttons_.push_back(std::move(stars));
    y += 56;
  }
  if (state.plays) {
    const auto count = static_cast<int>(std::min<uint64_t>(*state.plays, INT_MAX));
    m.addLabel(kLeft, y, kCoverWidth, 34, count ? stashPrinted(t.stashScene.played, count) : t.stashScene.notPlayed,
               kit::kWellSize, true);
    y += 34;
  }
  return y + kit::kSpaceTight;
}

void Menu::Impl::InfoLayout::movie(const MovieTvAbout& about) {
  const auto& title = about.title;
  const auto* version = title.version(about.versionId);
  const bool connected = MovieTvPages::infoConnected(m);
  MovieTvPages::infoArt(m);
  // A downloaded copy can have just the title and stream metadata.
  const bool hasOverview = !title.item.summary.empty() || !title.studio.empty() || !title.genres.empty() ||
                           std::any_of(title.people.begin(), title.people.end(), [](const MovieTvItem& p) {
                             return !p.title.empty() && (p.director || p.cast);
                           });
  if (!hasOverview) state.page = InfoMenu::Page::Details;
  const bool details = state.page == InfoMenu::Page::Details;
  double y = movieHistory(about, connected);
  if (!details) y = summaries(y);
  if (version && !version->parts.empty()) {
    MovieTvPages::infoDownload(m, *version);
    const auto& part = version->parts[streamPart(*version, v.playback.position)];
    const auto format = upper(part.container.empty() ? version->container : part.container);
    const auto duration = part.duration > 0 ? part.duration : version->duration;
    if (details) {
      facts(m, y, Icon::Storage, t.info.file,
            {{t.format, stashJoined({format, sizeText(part.bytes)})}, {t.info.fileName, part.name}});
    } else {
      summary(y, Icon::Storage, t.info.file,
              stashJoined({format, sizeText(part.bytes), duration > 0 ? formatTime(duration) : ""}), part.name);
    }
  }
  if (details)
    tracks(kBodyY, version);
  else
    overview(title, connected);
  if (!hasOverview) return;

  auto& action = m.buttons_.emplace_back();
  action.panel = kBrowser;
  action.part = PartKind::Dialog;
  action.icon = details ? Icon::ChevronLeft : Icon::Info;
  action.label = details ? t.info.overview : t.info.details;
  action.fontSize = kit::kRowSize;
  action.x = kRightX;
  action.y = kFooterY;
  action.w = std::min(kDetailsW / 2, m.textWidth(action.label, action.fontSize, false) + 96);
  action.h = kit::kRowStep;
  action.action = [&m = m, details] {
    m.info_->page = details ? InfoMenu::Page::Overview : InfoMenu::Page::Details;
    m.browserChanged();
    return MenuCommand{};
  };
  if (!details) {
    const auto delivery = about.offline                   ? t.offline.onDevice
                          : v.stream && v.stream->playing ? streamOutputText({v.stream->playing->mode})
                                                          : "";
    const double width = std::min(kDetailsW / 2, m.textWidth(delivery, kit::kWellSize, false) + 4);
    m.addLabel(kRight - width, kFooterY, width, kit::kRowStep, delivery, kit::kWellSize, true);
  }
}
