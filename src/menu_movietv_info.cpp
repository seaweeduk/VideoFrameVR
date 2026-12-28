// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_info.h"
#include "movietv_playback.h"
#include "thumbnailer.h"

#include <algorithm>
#include <cmath>

namespace {

using namespace info;
using Kind = ImageCache::Kind;
using Type = MovieTvItem::Type;
using View = MovieTvView;

constexpr double kPosterW = 172, kPosterH = kPosterW * 1.5;

// The saved row belongs to one server and one user. Never use the account
// currently selected in the browser for an open from another source.
const View::Server* infoServer(const MenuView& view) {
  const auto& about = view.movieAbout;
  if (!about || about->offlineOnly || about->serverId.empty() || about->service.empty() ||
      about->title.item.id.empty())
    return nullptr;
  for (const auto& s : view.movieTv->servers) {
    if (s.id != about->serverId || s.service != about->service) continue;
    const auto* active = std::get_if<View::Connected>(&s.connection);
    if (active && active->home) return &s;
  }
  return nullptr;
}

ImageCache::Request artRequest(const std::string& server, Kind kind, const std::string& ref, double w) {
  const char* shape = kind == Kind::Poster ? ":p:" : kind == Kind::Backdrop ? ":b:" : ":w:";
  return {kind, "movietv-picture:" + server + shape + ref, ref,
          static_cast<int>(std::ceil(w * menu_geometry::kRasterScale))};
}

}  // namespace

// A connection retains its last edit. Start from the title read at open, then
// follow only new edits, even when the user is browsing another page.
void Menu::Impl::MovieTvPages::advanceInfo(Impl& m, const MenuView& view) {
  const auto& item = view.movieAbout->title.item;
  if (view.movieAbout != m.view_.movieAbout) {
    if (m.page_ == Page::Info) {
      leaveInfo(m);
      m.side_.position = 0;
    }
    m.info_ = std::make_unique<InfoMenu>();
    m.info_->rating = item.userRating;
    m.info_->plays = item.playCount;
    return;
  }
  const auto* server = infoServer(view);
  const auto* before = infoServer(m.view_);
  if (!server || !before) return;
  const auto& update = std::get<View::Connected>(server->connection).update;
  if (!update || update == std::get<View::Connected>(before->connection).update) return;
  for (const auto& row : *update) {
    if (row.item.id != item.id) continue;
    m.info_->rating = row.item.userRating;
    m.info_->plays = row.item.playCount;
  }
}

bool Menu::Impl::MovieTvPages::infoConnected(Impl& m) {
  const auto* s = infoServer(m.view_);
  return s && std::get<View::Connected>(s->connection).browse.page;
}

void Menu::Impl::MovieTvPages::infoPerson(Impl& m, const MovieTvItem& person) {
  if (person.type == Type::Person) openInfoItem(m, person);
}

void Menu::Impl::MovieTvPages::infoGenre(Impl& m, const MovieTvItem& tag) {
  if (tag.type == Type::Tag && !tag.tagKind.empty()) openInfoItem(m, tag);
}

void Menu::Impl::MovieTvPages::openInfoItem(Impl& m, const MovieTvItem& item) {
  const auto* s = infoServer(m.view_);
  if (m.page_ != Page::Info || !s || item.id.empty() || item.title.empty()) return;
  const auto& active = std::get<View::Connected>(s->connection);
  if (!active.browse.page) return;

  // A scoped tag only makes sense while that library is still offered.
  const auto& libraries = active.home->libraries;
  const auto library = std::find_if(libraries.begin(), libraries.end(), [&](const auto& lib) {
    return !item.section.empty() && lib.id == item.section;
  });
  if (item.type == Type::Tag && !item.section.empty() && library == libraries.end()) return;
  show(m, s->id);
  if (library != libraries.end()) openLibrary(m, *library);
  openList(m, item.title, MovieTvQuery::related(item, m.view_.movieAbout->title.item.type == Type::Episode));
}

void Menu::Impl::MovieTvPages::infoPortrait(Impl& m, Button& b, const MovieTvItem& person) {
  const auto* s = infoServer(m.view_);
  if (!s || person.poster.empty() || !std::get<View::Connected>(s->connection).picture) return;
  auto& visible = state(m).visible;
  visible.push_back(artRequest(s->id, Kind::Poster, person.poster, b.w - 2 * kCardIn));
  b.thumbPath = visible.back().id;
}

void Menu::Impl::MovieTvPages::infoArt(Impl& m) {
  auto& st = state(m);
  auto& art = st.info;
  st.visible.clear();
  art = {};
  const auto& about = m.view_.movieAbout;
  const auto* s = infoServer(m.view_);
  if (s && std::get<View::Connected>(s->connection).picture) {
    syncPictures(st, s);
    const auto& title = about->title;
    const auto cut = title.playItems.find(about->versionId);
    const auto& item = cut == title.playItems.end() ? title.item : cut->second;
    if (!item.landscape.empty()) {
      const Kind shape = item.type == Type::Movie ? Kind::Backdrop : Kind::Landscape;
      st.visible.push_back(artRequest(s->id, shape, item.landscape, kCoverWidth));
      art.backdrop = st.visible.back().id;
    }
    if (!item.poster.empty() && (item.type == Type::Movie || item.landscape.empty())) {
      st.visible.push_back(artRequest(s->id, Kind::Poster, item.poster, kPosterW));
      art.poster = st.visible.back().id;
    }
  } else if (st.pictures) {
    st.pictures->dropDemand();
  }
  // A downloaded poster is a local photo. It must never reach a server.
  if (about && about->offline && !about->offlinePoster.empty() && st.visible.empty() &&
      m.view_.thumbnails && m.thumbnailer_)
    m.thumbnailer_->want({about->offlinePoster},
                         static_cast<int>(std::ceil(kCoverWidth * menu_geometry::kRasterScale)));
}

void Menu::Impl::MovieTvPages::drawInfoArt(Impl& m, cairo_t* cr) {
  if (!m.movieTv_ || !m.view_.movieAbout) return;
  // The layout now has both the fixed cover and this page of cast cards.
  // Submit them together even if the redraw only touches the side column.
  if (const auto* s = infoServer(m.view_)) wantPictures(*m.movieTv_, *s);
  if (m.paintedPart(cr, kLeft, kPagePad, kCoverWidth, kCoverH) == Painted::None) return;
  const auto& art = m.movieTv_->info;
  const auto& about = *m.view_.movieAbout;
  const bool wide = !art.backdrop.empty() && m.pictureOf(cr, art.backdrop, kLeft, kPagePad, kCoverWidth, kCoverH);
  const double x = kLeft + (wide ? kit::kSpace : (kCoverWidth - kPosterW) / 2);
  const double y = kPagePad + (wide ? kCoverH - kPosterH - kit::kSpace : (kCoverH - kPosterH) / 2);
  const bool poster = !art.poster.empty() && m.pictureOf(cr, art.poster, x, y, kPosterW, kPosterH);
  if (wide) {
    m.drawThumbnail(cr, art.backdrop, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
  } else if (!poster && about.offline && !about.offlinePoster.empty() && m.view_.thumbnails &&
             m.thumbnailer_ && m.thumbnailer_->find(about.offlinePoster)) {
    m.drawThumbnail(cr, about.offlinePoster, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
  } else {
    m.drawFinish(cr, Finish::Sunk, kLeft, kPagePad, kCoverWidth, kCoverH, kit::kCorner);
    if (!poster) {
      const auto ink = m.palette().textDim;
      const auto& item = about.title.item;
      const double cy = kPagePad + kCoverH / 2;
      m.drawIcon(cr, Icon::Film, kLeft + kCoverWidth / 2, cy - kit::kSpaceWide, kit::kStripButton,
                 ink.r, ink.g, ink.b);
      m.drawText(cr, item.showTitle.empty() ? item.title : item.showTitle, kLeft + kit::kSpaceEdge,
                 cy + kit::kSpace, kCoverWidth - 2 * kit::kSpaceEdge, kit::kGroupTitle, kit::kRowSize,
                 false, true, ink.r, ink.g, ink.b);
    }
  }
  if (poster) {
    m.drawFinish(cr, Finish::Raised, x, y, kPosterW, kPosterH, kit::kPieceCorner);
    m.drawThumbnail(cr, art.poster, x, y, kPosterW, kPosterH, kit::kPieceCorner);
  }
}

void Menu::Impl::MovieTvPages::drawInfoPortraits(Impl& m, cairo_t* cr) {
  const auto& side = m.side_;
  cairo_save(cr);
  cairo_rectangle(cr, side.x, side.y, side.w, side.h);
  cairo_clip(cr);
  for (const auto& b : m.buttons_) {
    if (b.panel != kBrowser || !b.side || !b.card || b.part != PartKind::List ||
        m.paintedPart(cr, b.x, b.y, b.w, b.h) == Painted::None)
      continue;
    m.drawFinish(cr, Finish::Raised, b.x, b.y, b.w, b.h, kCardCorner);
    drawCard(m, cr, b);
  }
  cairo_restore(cr);
}

void Menu::Impl::MovieTvPages::leaveInfo(Impl& m) {
  if (!m.movieTv_) return;
  auto& st = *m.movieTv_;
  st.info = {};
  st.visible.clear();
  if (st.pictures) st.pictures->dropDemand();
}
