// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_grid.h"
#include "menu_movietv_settings.h"
#include "menu_stash.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

using Source = MovieTvQuery::Source;

void Menu::Impl::MovieTvPages::foldedPath(Impl& m, size_t end, double x) {
  double right = x + kBrowserRowH;
  Button& more = m.headerButton(right, "…", [&m] {
    m.openList_.toggle(Dropdown::Path);
    return MenuCommand{};
  }, false);
  more.opens = Dropdown::Path;
  more.latched = m.openList_.is(Dropdown::Path);
  more.bare = true;
  more.x = x;
  more.w = kBrowserRowH;
  if (!more.latched) return;
  const auto& entries = state(m).stack.path();
  const double left = more.x;
  const double step = strip::kListItemH + kit::kSpacePiece;
  const size_t rows = size_t((kListBottom - kBrowserToolsY) / step);
  const size_t columns = (end - 2) / rows + 1;
  const double width = std::min(480., (kContentRight - left) / columns);
  for (size_t i = 1; i < end; ++i) {
    const auto& name = entries[i].name;
    auto b = m.textButton(name, Icon::None, [&m, i] {
      state(m).stack.back(i);
      changed(m);
      return MenuCommand{};
    });
    b.x = left + (i - 1) / rows * width;
    b.y = kBrowserToolsY + ((i - 1) % rows) * step;
    b.w = width - kit::kSpacePiece;
    b.h = strip::kListItemH;
    b.panel = kBrowser;
    b.popup = true;
    b.part = PartKind::ListItem;
    b.fontSize = kit::kRowSize;
    if (m.shortened(name, b.fontSize, b.w - 2 * kit::kSpace, 1)) b.tooltip = name;
    m.buttons_.push_back(std::move(b));
  }
}

void Menu::Impl::MovieTvPages::path(Impl& m) {
  const auto& entries = state(m).stack.path();
  const auto* currentServer = server(m, m.view_);
  const auto root = currentServer ? movieTvServerName(*m.view_.movieTv, *currentServer) : entries.front().name;
  auto go = [&m](size_t level) {
    return [&m, level] {
      auto& stack = state(m).stack;
      if (level + 1 == stack.path().size()) {
        m.setListPosition(0);
      } else {
        stack.back(level);
        changed(m);
      }
      return MenuCommand{};
    };
  };
  double x = kContentLeft;
  const auto* film = std::get_if<MovieTvFilm>(&entries.back().screen);
  Button& back = m.addRound(Icon::ChevronLeft, m.text().back, go(entries.size() - 2),
                            x, kBrowserRowY, kBrowserRowH);
  if (film && film->reviewing()) back.action = [&m] { return closeReview(m); };
  back.panel = kBrowser;
  back.bare = true;
  x += kBrowserRowH + kit::kSpace;
  // Titles have a heading in the backdrop. The last crumb above it
  // returns to the actual page of origin, including the server's home.
  const auto* grid = std::get_if<MovieTvStack::Grid>(&entries.back().screen);
  double end = kContentRight;
  if (grid && grid->list.known()) {
    std::string status = stashNumber(grid->list.total());
    if (!grid->list.query().filters.empty() && grid->list.unfiltered() &&
        *grid->list.unfiltered() >= grid->list.total()) {
      char count[128];
      std::snprintf(count, sizeof(count), m.text().movieTv.filteredCount, status.c_str(),
                    stashNumber(*grid->list.unfiltered()).c_str());
      status = count;
    }
    const double w = m.textWidth(status, kit::kRowSize, false) + 4;
    m.addLabel(end - w, kBrowserRowY, w, kBrowserRowH, status, kit::kRowSize, true);
    end -= w + kit::kSpace;
  }
  const bool titled = grid || std::holds_alternative<MovieTvStack::Search>(entries.back().screen);
  const size_t count = entries.size() - (titled ? 0 : 1);
  double needed = 0;
  for (size_t i = 0; i < count; ++i)
    needed += m.textWidth(i ? entries[i].name : root, i + 1 == entries.size() ? kit::kTitleSize : kit::kRowSize, false)
              + 2 * kit::kSpace + kit::kRowSize;
  const size_t keep = titled ? 2 : 1;
  const bool fold = count > keep + 1 && needed > end - x;
  for (size_t i = 0; i < count; ++i) {
    if (fold && i == 1) {
      foldedPath(m, count - keep, x);
      x += kBrowserRowH + kit::kSpace;
      i = count - keep;
    }
    const bool current = i + 1 == entries.size();
    const auto& name = i ? entries[i].name : root;
    const auto size = current ? kit::kTitleSize : kit::kRowSize;
    const double natural = m.textWidth(name, size, false) + 2 * kit::kSpace;
    const size_t left = fold && !i ? keep + 2 : count - i;
    const double w = std::min(natural, (end - x - (left - 1) * kit::kRowSize) / left);
    Button b = m.textButton(name, Icon::None, go(i));
    b.panel = kBrowser;
    b.x = x;
    b.y = kBrowserRowY;
    b.w = w;
    b.h = kBrowserRowH;
    b.bare = true;
    b.fontSize = size;
    if (w < natural) b.tooltip = name;
    m.buttons_.push_back(std::move(b));
    x += w;
    if (i + 1 < count) {
      auto& arrow = m.addRound(Icon::Chevron, name, go(i), x, kBrowserRowY + (kBrowserRowH - kit::kRowSize) / 2,
                               kit::kRowSize);
      arrow.panel = kBrowser;
      arrow.bare = true;
      arrow.iconSize = kit::kRowSize;
      x += kit::kRowSize;
    }
  }
}

void Menu::Impl::MovieTvPages::layoutRetry(Impl& m) {
  double right = kContentRight;
  m.headerButton(right, m.text().network.tryAgain, [&m] {
    state(m).stack.retry();
    m.dirty_ = true;
    return MenuCommand{};
  }, true).y = kBrowserToolsY;
}

static bool titleOrder(const MovieTvList& list) {
  const auto& key = list.query().sort;
  return key.empty() || std::any_of(list.sorts().begin(), list.sorts().end(),
                                   [&](const auto& field) { return field.id == key && field.alphabetic; });
}

bool MovieTvMenu::LetterRun::advance(double now, double row) {
  const double dt = now - at, step = row - position;
  if (dt <= 0 || dt > 0.1 || step == 0 || step * speed < 0) {
    *this = {now, row};
    return false;
  }
  at = now;
  position = row;
  // ListScroll reaches 14 rows/s before its long-push boost. Smooth over
  // 25 ms so pixel rounding and frame jitter don't keep restarting a run.
  constexpr double smoothing = 0.025, fast = 10;
  speed = (smoothing * speed + step) / (smoothing + dt);
  if (std::abs(speed) < fast) {
    seconds = rows = 0;
    return false;
  }
  seconds += dt;
  rows += std::abs(step);
  return seconds >= 0.35 && rows >= 5;
}

void Menu::Impl::MovieTvPages::scrollLetter(Impl& m) {
  auto& list = m.list_;
  auto& st = state(m);
  const auto* grid = std::get_if<MovieTvStack::Grid>(&st.stack.top().screen);
  // One stick sample per menu update. A drag, glide or jump can also
  // move the viewport, and a stick held against an end doesn't move it.
  const double at = std::exchange(list.stickAt, 0.);
  const double position = list.offset + list.fraction;
  bool visible = false;
  if (at && position > 0 && position < list.count - list.rows && !m.openList_.any() &&
      !m.holding<ListDrag>() && !m.holding<ScrollbarPress>() && grid && !grid->folders &&
      grid->list.query().source == Source::Library && titleOrder(grid->list)) {
    if (st.letterRun) visible = st.letterRun->advance(at, position);
    else st.letterRun = MovieTvMenu::LetterRun{at, position};
  } else {
    st.letterRun.reset();
  }
  if (visible == list.fixed.has_value()) return;
  constexpr int half = 72;
  const int x = int((list.left + kit::kSpace + list.right - kScrollbarRoom) / 2);
  const int y = int((list.top + list.bottom) / 2);
  const Damage box{x - half, y - half, x + half, y + half};
  if (visible) list.fixed = box;
  else list.fixed.reset();
  m.browserChanged(box.y0, box.y1, box.x0, box.x1);
}

void Menu::Impl::MovieTvPages::drawLetter(Impl& m, cairo_t* cr, const MovieTvList& list) {
  const auto& box = *m.list_.fixed;
  const int row = m.list_.offset + (m.list_.fraction >= 0.5);
  const int index = row * kGridColumns;
  int position = list.query().descending ? list.total() - index - 1 : index;
  std::string text;
  for (const auto& letter : list.letters()) {
    if (position < letter.count) {
      text = letter.title;
      break;
    }
    position -= letter.count;
  }
  if (text.empty()) {
    const auto* item = list.at(index);
    if (!item) return;
    const auto& title = item->sortTitle.empty() ? item->title : item->sortTitle;
    if (title.empty()) return;
    char letter[8];
    const int n = g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(title.c_str())), letter);
    text.assign(letter, n);
  }
  const int w = box.x1 - box.x0;
  roundedRect(cr, box.x0, box.y0, w, w, kit::kCorner);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.86);
  cairo_fill(cr);
  m.drawText(cr, text, box.x0, box.y0, w, w, 88, true, true, 1, 1, 1);
}

void Menu::Impl::MovieTvPages::letterRail(Impl& m, MovieTvStack::Grid& grid) {
  const auto& list = grid.list;
  if (list.letters().empty()) return;
  Button well;
  well.panel = kBrowser;
  well.well = true;
  well.x = m.list_.right - kScrollbarRoom + kit::kSpace;
  well.y = m.list_.top;
  well.w = kRailWidth;
  well.h = m.list_.bottom - m.list_.top;
  m.buttons_.push_back(well);
  constexpr char keys[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  constexpr int count = sizeof(keys) - 1;
  constexpr double inset = kit::kSpacePiece;
  const double pitch = (well.h - 2 * inset) / count;
  std::map<std::string, int> offsets;
  const bool reorder = !titleOrder(list);
  const bool reverse = !reorder && list.query().descending;
  int next = 0;
  for (const auto& row : list.letters()) {
    if (row.count) offsets.emplace(row.title, reverse ? list.total() - next - row.count : next);
    next += row.count;
  }
  for (int i = 0; i < count; ++i) {
    const std::string key(1, keys[i]);
    const auto found = offsets.find(key);
    const int target = found == offsets.end() ? -1 : found->second;
    auto b = m.textButton(key, Icon::None, [&m, target, reorder] {
      auto& entry = state(m).stack.top();
      auto& grid = std::get<MovieTvStack::Grid>(entry.screen);
      if (reorder) {
        auto query = grid.list.query();
        query.sort.clear();
        query.descending = false;
        grid.list.reset(std::move(query));
      }
      grid.landed = target;
      grid.forward = true;
      const int last = std::max(0, m.list_.count - m.list_.rows);
      grid.scroll = entry.position = std::min(last, target / kGridColumns);
      changed(m);
      return MenuCommand{};
    });
    b.panel = kBrowser;
    b.x = well.x + inset;
    b.y = well.y + inset + i * pitch;
    b.h = pitch - 1;  // buttonAt includes both edges
    b.w = well.w - 2 * inset;
    b.radius = kit::kPieceCorner;
    b.fontSize = kHintSize;
    b.bare = true;
    b.disabled = target < 0;
    b.latched = grid.landed == target;
    m.buttons_.push_back(std::move(b));
  }
}

void Menu::Impl::MovieTvPages::libraryTools(Impl& m, MovieTvStack::Grid& grid) {
  auto& list = grid.list;
  const auto& t = m.text().movieTv;
  double right = kContentRight;
  if (list.error()) {
    layoutRetry(m);
    right = m.buttons_.back().x - kit::kSpace;
  } else if (m.list_.count > m.list_.rows) {
    right = m.toolsJumps(kBrowserToolsY,
        [&m] { m.list_.setPosition(0); return MenuCommand{}; },
        [&m] { m.list_.setPosition(m.list_.count - m.list_.rows); return MenuCommand{}; });
  }
  if (list.query().source != Source::Library) return;
  if (list.browse().search) searchButton(m, right, kBrowserToolsY);
  if (!grid.folders && abilities(m).collections)
    m.headerButton(right, t.collections, [&m, section = list.query().id] {
      openList(m, m.text().movieTv.collections, {Source::Collections, section});
      return MenuCommand{};
    }, false).y = kBrowserToolsY;
  auto sort = [&m](const std::string& id, bool descending) {
    return [&m, id, descending] {
      auto& entry = state(m).stack.top();
      auto& grid = std::get<MovieTvStack::Grid>(entry.screen);
      auto query = grid.list.query();
      query.sort = id;
      query.descending = descending;
      if (m.folders_) m.folders_->setLibraryOrder(state(m).serverId, query.id, {id, descending});
      grid.list.reset(std::move(query));
      grid.landed.reset();
      grid.forward = true;
      grid.scroll = entry.position = 0;
      changed(m);
      return MenuCommand{};
    };
  };
  double x = kContentLeft;
  if (!list.sorts().empty()) {
    const auto& query = list.query();
    int chosen = 0;
    std::vector<SortField> fields;
    for (const auto& field : list.sorts()) {
      if (field.id == query.sort) chosen = static_cast<int>(fields.size());
      fields.push_back({field.label ? t.*field.label : field.title, sort(field.id, field.descending),
                        field.random ? Icon::Shuffle : Icon::None});
    }
    const bool random = list.sorts()[chosen].random;
    const bool ascending = !query.descending;
    x = m.toolsSort(x, kBrowserToolsY, fields, chosen, ascending,
                    random ? t.shuffleAgain : ascending ? t.ascending : t.descending,
                    sort(list.sorts()[chosen].id, random ? query.descending : ascending));
  }
  if (!list.filters().empty()) layoutFilters(m, grid, x);
}

void Menu::Impl::MovieTvPages::layoutLibrary(Impl& m, MovieTvStack::Grid& grid,
                                            std::vector<ImageCache::Request>& ahead) {
  auto& list = grid.list;
  m.list_.top = kGridTop;
  if (!list.total()) {
    if (!list.known()) list.want(0, 2 * kGridColumns, true);
    libraryTools(m, grid);
    return;
  }
  const double position = m.list_.offset + m.list_.fraction;
  // A click can move the list after this frame's stick sample. Don't
  // copy the old letter into a different row on the new page.
  auto& run = state(m).letterRun;
  if (run && run->position != position) {
    run.reset();
    if (m.list_.fixed) {
      m.list_.fixed.reset();
      m.list_.drawn.reset();
    }
  }
  if (position != grid.scroll) {
    grid.forward = position > grid.scroll;
    if (grid.landed) {
      grid.landed.reset();
      m.browserChanged();
    }
  }
  grid.scroll = position;
  // Keep the stationary rail outside the columns shiftList copies, even
  // before the index arrives. The scrollbar stays at the panel edge.
  const bool rail = list.browse().letters && list.query().source == Source::Library;
  constexpr double railRoom = kRailWidth + kit::kSpace;
  if (rail) m.list_.right -= railRoom;
  constexpr auto poster = ImageCache::Kind::Poster;
  // Align the first card with the shelf headings. This also leaves room for
  // two full rows, including the space below the second row.
  const CardGrid window = CardGrid::layout(m, list.total(), m.list_.left + kit::kSpace, kGridColumns, kGalleryGap,
      [](double w) { return cardHeight(w, poster); }, [&](int i, CardGrid::Cell cell) {
        if (const auto* item = list.at(i)) {
          card(m, *item, poster, cell.x, cell.y, cell.w).latched = grid.landed == i;
        } else {
          auto& b = card(m, {}, poster, cell.x, cell.y, cell.w);
          b.icon = Icon::None;
        }
      });
  if (rail) {
    if (m.buttons_.back().part == PartKind::Scrollbar) m.buttons_.back().x += railRoom;
    letterRail(m, grid);
  }
  list.want(window.first, window.end - window.first, grid.forward);
  libraryTools(m, grid);
  for (int i = 0; i < window.page; ++i) {
    const int index = grid.forward ? window.end + i : window.first - i - 1;
    if (const auto* item = list.at(index)) {
      auto r = pictureRequest(*item, poster, window.width);
      if (!r.url.empty()) ahead.push_back(std::move(r));
    }
  }
}
