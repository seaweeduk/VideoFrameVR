// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_style.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

using Layout = MovieTvShelf::Layout;
using Kind = ImageCache::Kind;
using Request = ImageCache::Request;
using Type = MovieTvItem::Type;

constexpr char kPictureKey[] = "movietv-picture:";

}  // namespace

Request Menu::Impl::MovieTvPages::pictureRequest(const MovieTvItem& item, Kind shape, double w) {
  Request r;
  r.kind = shape;
  r.url = shape == Kind::Poster ? item.poster : item.landscape;
  r.width = static_cast<int>(std::ceil((w - 2 * kCardIn) * menu_geometry::kRasterScale));
  return r;
}

namespace {

std::string detail(const MovieTvItem& item, const MovieTvStrings& t) {
  if (item.type == Type::Unsupported) return t.unsupportedItem;
  std::string jobs;
  auto append = [&](const std::string& name) {
    if (!jobs.empty()) jobs += " · ";
    jobs += name;
  };
  if (item.director) append(t.directed);
  if (item.writer) append(t.wrote);
  if (!item.role.empty()) {
    char role[1024];
    std::snprintf(role, sizeof(role), t.asRole, item.role.c_str());
    append(role);
  } else if (item.cast) append(t.cast);
  if (!jobs.empty()) return jobs;
  if (item.type == Type::Episode && item.episode > 0) {
    const std::string season = item.season > 0 ? "S" + std::to_string(item.season) + " · " : "";
    return season + "E" + std::to_string(item.episode);
  }
  if (!item.showTitle.empty() && item.showTitle != item.title) return item.title;
  return item.year > 0 ? std::to_string(item.year) : "";
}

}  // namespace

// One horizontal page at a time. The position belongs to the shelf, so
// scrolling it off screen and back doesn't switch it to its first page.
struct Menu::Impl::MovieTvPages::Shelf {
  const MovieTvShelf& source;
  std::string title;
  Kind shape;
  size_t columns;
  double top, w, h;
  const std::vector<MovieTvLibrary>* libraries = nullptr;

  size_t pages() const { return (source.items.size() + columns - 1) / columns; }
};

void Menu::Impl::MovieTvPages::layoutHome(Impl& m, const MovieTvHome& home, std::vector<Request>& ahead) {
  const auto& t = m.text().movieTv;
  std::vector<Shelf> rows;
  double height = 0;
  auto add = [&](const MovieTvShelf& source, const std::string& title) {
    if (source.items.empty()) return;
    const bool wide = source.layout == Layout::Continue || source.layout == Layout::NextUp ||
                      source.layout == Layout::Wide;
    const Kind shape = wide ? Kind::Landscape : Kind::Poster;
    const int columns = wide ? kWideColumns : kPosterColumns;
    const double w = m.gridCellWidth(m.list_.left, columns, kGalleryGap);
    const double h = cardHeight(w, shape);
    rows.push_back({source, source.label ? t.*source.label : title, shape, static_cast<size_t>(columns), height, w, h});
    height += kit::kGroupTitle + h + kit::kSpaceEdge;
  };
  auto named = [&](Layout layout, const char* title) {
    for (const auto& s : home.shelves)
      if (s.layout == layout) add(s, title);
  };
  named(Layout::Continue, t.continueWatching);
  named(Layout::NextUp, t.nextUp);
  named(Layout::RecentMovies, t.recentMovies);
  named(Layout::RecentShows, t.recentShows);

  MovieTvShelf libraries;
  libraries.layout = Layout::Wide;
  if (!home.libraries.empty()) {
    for (const auto& library : home.libraries) {
      MovieTvItem& item = libraries.items.emplace_back();
      item.title = library.title;
      // A recent shelf belongs to the whole server. Only associate it
      // with a library when there's just one of that type.
      using Library = MovieTvLibrary::Type;
      if ((library.type != Library::Movies && library.type != Library::Shows) ||
          std::count_if(home.libraries.begin(), home.libraries.end(),
                        [&](const auto& other) { return other.type == library.type; }) != 1)
        continue;
      const Layout match = library.type == Library::Movies ? Layout::RecentMovies : Layout::RecentShows;
      for (const auto& row : rows) {
        if (row.source.layout != match) continue;
        for (const auto& recent : row.source.items)
          if (!recent.landscape.empty()) {
            item.landscape = recent.landscape;
            break;
          }
        break;
      }
    }
    add(libraries, t.libraries);
    rows.back().libraries = &home.libraries;
  }
  for (const auto& s : home.shelves)
    if (s.layout == Layout::Posters || s.layout == Layout::Wide) add(s, s.title);
  if (rows.empty()) return;

  auto& list = m.list_;
  const double view = list.bottom - list.top;
  height -= kit::kSpaceEdge - kit::kSpaceTight;
  list.rowHeight = kScrollStep;
  list.rows = static_cast<int>(view / kScrollStep);
  list.count = list.rows + static_cast<int>(std::ceil(std::max(0.0, height - view) / kScrollStep));
  int first, end;
  m.clampScroll(list.count, list.rows, first, end);
  auto& page = state(m).home();
  page.pages.resize(rows.size());
  const double position = list.offset + list.fraction;
  if (position != page.scroll) page.forward = position > page.scroll;
  page.scroll = position;
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto& row = rows[i];
    const double y = list.top + row.top - position * kScrollStep;
    const double bottom = y + kit::kGroupTitle + row.h;
    const bool visible = bottom > list.top - 2 && y < list.bottom;
    if (visible || (page.forward ? y >= list.bottom && y < list.bottom + view
                                : bottom <= list.top && bottom > list.top - view))
      shelf(m, row, i, y, visible, ahead);
  }
  m.addScrollbar();
}

void Menu::Impl::MovieTvPages::heading(Impl& m, const Shelf& row, size_t index, double y) {
  double right = m.list_.right - kScrollbarRoom;
  const double x = m.list_.left + kit::kSpace;
  if (row.pages() > 1) {
    const size_t page = state(m).home().pages[index], count = row.pages();
    auto arrow = [&](Icon icon, size_t target) {
      right -= kit::kGroupTitle;
      const std::string tip = row.title + " · " + std::to_string(target + 1) + " / " + std::to_string(count);
      auto& b = m.addRound(icon, tip, [&m, index, target] {
        state(m).home().pages[index] = target;
        return MenuCommand{};
      }, right, y, kit::kGroupTitle);
      b.panel = kBrowser;
      b.bare = b.scrolls = true;
      right -= kit::kSpaceTight;
    };
    arrow(Icon::Chevron, (page + 1) % count);
    const std::string number = std::to_string(page + 1) + " / " + std::to_string(count);
    const double w = m.textWidth(number, kHintSize, false) + 2;
    right -= w;
    m.addLabel(right, y, w, kit::kGroupTitle, number, kHintSize, true).scrolls = true;
    right -= kit::kSpaceTight;
    arrow(Icon::ChevronLeft, (page + count - 1) % count);
  }
  Button b;
  b.panel = kBrowser;
  b.part = PartKind::List;
  b.look = static_cast<int>(ListLook::None);  // drawn with its cards in drawCards()
  b.scrolls = true;
  b.x = x;
  b.y = y;
  b.w = right - x;
  b.h = kit::kGroupTitle;
  b.label = row.title;
  m.buttons_.push_back(std::move(b));
}

void Menu::Impl::MovieTvPages::shelf(Impl& m, const Shelf& row, size_t index, double y, bool visible,
                                     std::vector<Request>& ahead) {
  auto& page = state(m).home().pages[index];
  page = std::min(page, row.pages() - 1);
  if (visible && y + kit::kGroupTitle > m.list_.top - 2) heading(m, row, index, y);
  y += kit::kGroupTitle;
  const size_t start = page * row.columns;
  const size_t end = std::min(start + row.columns, row.source.items.size());
  for (size_t i = start; i < end; ++i) {
    const auto& item = row.source.items[i];
    if (!visible || y >= m.list_.bottom) {
      Request r = pictureRequest(item, row.shape, row.w);
      if (!r.url.empty()) ahead.push_back(std::move(r));
      continue;
    }
    const double x = m.list_.left + (i - start) * (row.w + kGalleryGap);
    Button& b = card(m, item, row.shape, x, y, row.w);
    if (row.libraries) {
      b.icon = Icon::Library;
      b.action = [&m, lib = row.libraries->at(i)] {
        openLibrary(m, lib);
        return MenuCommand{};
      };
    } else if (row.source.layout == Layout::Continue || row.source.layout == Layout::NextUp) {
      b.action = [&m, id = item.id] { return play(m, id, {}, false); };
    }
  }
}

// The two card shapes differ only in their art and aspect ratio. Keep the
// hit box and picture key on the list button for scrolling and partial redraw.
double Menu::Impl::MovieTvPages::cardHeight(double w, Kind shape) {
  const double picture = std::round((w - 2 * kCardIn) * (shape == Kind::Poster ? 1.5 : 9.0 / 16));
  return kCardIn + picture + kCardNameGap + 2 * kCardLine + kit::kSpace;
}

Menu::Impl::Button& Menu::Impl::MovieTvPages::card(Impl& m, const MovieTvItem& item, Kind shape,
                                                  double x, double y, double w) {
  auto& st = state(m);
  Button b;
  b.panel = kBrowser;
  b.card = b.scrolls = true;
  b.part = PartKind::List;
  b.look = static_cast<int>(ListLook::None);
  b.radius = kCardCorner;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = cardHeight(w, shape);
  b.label = item.showTitle.empty() ? item.title : item.showTitle;
  b.detail = detail(item, m.text().movieTv);
  b.disabled = item.type == Type::Unsupported;
  b.icon = b.disabled ? Icon::Warning : item.type == Type::Folder ? Icon::Folder :
           item.type == Type::Person ? Icon::People :
           item.type == Type::Playlist || item.type == Type::Collection ? Icon::Layers : Icon::Film;
  if (!b.disabled && (!item.id.empty() || item.type == Type::Person)) {
    b.action = [&m, item] {
      openItem(m, item);
      return MenuCommand{};
    };
  }
  Request r = pictureRequest(item, shape, w);
  if (!r.url.empty()) {
    // Only the menu needs an id. ImageCache keys sized pictures by reference,
    // shape and width in this server's folder.
    r.id = kPictureKey + st.serverId + (shape == Kind::Poster ? ":p:" : ":w:") + r.url;
    b.thumbPath = r.id;
    st.visible.push_back(std::move(r));
  }
  if (m.shortened(b.label, kit::kRowSize, w - 2 * kit::kSpace, 1)) b.tooltip = b.label;
  if (item.type == Type::Episode && item.title != b.label)
    b.tooltip += (b.tooltip.empty() ? "" : "\n") + item.title;
  if (!b.detail.empty() && m.shortened(b.detail, kHintSize, w - 2 * kit::kSpace, 1))
    b.tooltip += (b.tooltip.empty() ? b.label : "") + "\n" + b.detail;
  b.on = item.watched && !b.disabled;
  if (b.on) {
    if (!b.tooltip.empty()) b.tooltip += '\n';
    b.tooltip += m.text().movieTv.watched;
  }
  if (!b.disabled && item.position > 0 && !(item.watched && item.type == Type::Episode)) {
    b.length = formatTime(item.position);
    if (item.duration >= item.position) {
      b.length += " / " + formatTime(item.duration);
      const double bottom = y + b.h - kit::kSpace - 2 * kCardLine - kCardNameGap;
      st.progress.push_back({x + kCardIn, bottom, w - 2 * kCardIn, item.position / item.duration});
    }
    // Keep the year or credit readable on narrow posters. The progress bar
    // stays visible even when the times only fit in the tooltip.
    const double room = w - 3 * kit::kSpace - m.textWidth(b.detail, kHintSize, false) - 2;
    if (!b.detail.empty() && m.textWidth(b.length, kHintSize, false) > room) {
      if (!b.tooltip.empty()) b.tooltip += '\n';
      b.tooltip += b.length;
      b.length = formatTime(item.position);
      if (m.textWidth(b.length, kHintSize, false) > room) b.length.clear();
    }
  }
  m.buttons_.push_back(std::move(b));
  return m.buttons_.back();
}

void Menu::Impl::MovieTvPages::drawCards(Impl& m, cairo_t* cr) {
  const auto pal = m.palette();
  cairo_save(cr);
  cairo_rectangle(cr, m.list_.left, m.list_.top - 2, m.list_.right - m.list_.left,
                  m.list_.bottom - m.list_.top + 2);
  cairo_clip(cr);
  for (const Button& b : m.buttons_) {
    if (b.panel != kBrowser || !b.scrolls || b.popup || b.nav || b.part != PartKind::List ||
        b.look != static_cast<int>(ListLook::None) || m.paintedPart(cr, b.x, b.y, b.w, b.h) == Painted::None)
      continue;
    if (b.card) drawCard(m, cr, b);
    else m.drawTextEnd(cr, b.label, b.x, b.y, b.w, b.h, kit::kGroupTitleSize, true,
                       pal.textDim.r, pal.textDim.g, pal.textDim.b);
  }
  for (const auto& bar : state(m).progress) {
    cairo_save(cr);
    roundedRect(cr, bar.x, bar.bottom - 2 * kit::kPieceCorner, bar.width, 2 * kit::kPieceCorner,
                kit::kPieceCorner);
    cairo_clip(cr);
    cairo_rectangle(cr, bar.x, bar.bottom - 2 * kProgressH, bar.width, 2 * kProgressH);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.82);
    cairo_fill(cr);
    cairo_rectangle(cr, bar.x, bar.bottom - kProgressH, bar.width, kProgressH);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.26);
    cairo_fill(cr);
    cairo_rectangle(cr, bar.x, bar.bottom - kProgressH, bar.width * bar.fraction, kProgressH);
    setColor(cr, pal.accent);
    cairo_fill(cr);
    cairo_restore(cr);
  }
  cairo_restore(cr);
}

void Menu::Impl::MovieTvPages::drawCard(Impl& m, cairo_t* cr, const Button& b) {
  const auto pal = m.palette();
  const double px = b.x + kCardIn, py = b.y + kCardIn, pw = b.w - 2 * kCardIn;
  const double x = b.x + kit::kSpace, w = b.w - 2 * kit::kSpace;
  const double name = b.y + b.h - kit::kSpace - 2 * kCardLine;
  const double ph = name - kCardNameGap - py;
  if (m.paintedPart(cr, px, py, pw, ph) != Painted::None) {
    if (!b.thumbPath.empty()) {
      m.drawThumbnail(cr, b.thumbPath, px, py, pw, ph, kit::kPieceCorner);
    } else {
      m.drawFinish(cr, Finish::Sunk, px, py, pw, ph, kit::kPieceCorner);
      m.drawIcon(cr, b.icon, px + pw / 2, py + ph / 2, kit::kStripButton,
                 pal.faint.r, pal.faint.g, pal.faint.b);
    }
    if (b.on) {
      const double cx = px + pw - kTickInset - kTick / 2, cy = py + kTickInset + kTick / 2;
      cairo_arc(cr, cx, cy, kTick / 2, 0, 2 * M_PI);
      cairo_set_source_rgba(cr, 0, 0, 0, 0.78);
      cairo_fill(cr);
      m.drawIcon(cr, Icon::Check, cx, cy, kHintSize);
    }
  }
  const auto titleInk = b.disabled ? pal.faint : pal.text;
  m.drawTextEnd(cr, b.label, x, name, w, kCardLine, kit::kRowSize, false, titleInk.r, titleInk.g, titleInk.b);
  const double y = name + kCardLine;
  double room = w;
  if (!b.length.empty()) {
    const double tw = std::min(w, m.textWidth(b.length, kHintSize, false) + 2);
    m.drawText(cr, b.length, x + w - tw, y, tw, kCardLine, kHintSize, false, false,
               pal.textDim.r, pal.textDim.g, pal.textDim.b);
    room -= tw + kit::kSpace;
  }
  const auto ink = pal.textDim;
  m.drawTextEnd(cr, b.detail, x, y, room, kCardLine, kHintSize, false, ink.r, ink.g, ink.b);
}

bool Menu::Impl::MovieTvPages::isPicture(const std::string& key) {
  return key.compare(0, sizeof(kPictureKey) - 1, kPictureKey) == 0;
}

const Request* Menu::Impl::MovieTvPages::request(const Impl& m, const std::string& key) {
  if (m.movieTv_ && m.movieTv_->pictures)
    for (const auto& r : m.movieTv_->visible)
      if (r.id == key) return &r;
  return nullptr;
}

cairo_surface_t* Menu::Impl::MovieTvPages::picture(const Impl& m, const std::string& key, double) {
  const auto* r = request(m, key);
  return r ? m.movieTv_->pictures->cache->find(*r) : nullptr;
}

bool Menu::Impl::MovieTvPages::pictureComing(const Impl& m, const std::string& key) {
  const auto* r = request(m, key);
  return r && !m.movieTv_->pictures->cache->failed(*r);
}
