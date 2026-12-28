// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_style.h"

#include "menu_stash.h"
#include "menu_stash_covers.h"
#include "menu_stash_scenes.h"
#include "stash.h"

#include <algorithm>
#include <filesystem>
#include <random>

// The Scenes page (docs/stash.md): the filter rail on the left, active
// filters as chips above the results, the results as a grid of tiles or a
// list, and in place of the results a full list of performers, tags,
// studios, years, a named look's values or the pinned lists. The query runs
// only when the list, the catalog or the male performers setting changes
// (well under a millisecond); the rail and the full list are made from its
// result then, and each layout adds buttons only for what shows.
// Its rail, chips and full lists are in menu_stash_filters.cpp, its results'
// grid and list in menu_stash_results.cpp.

using namespace scenes_page;

namespace {

// The Sort by fields, in the dropdown's order: the dates together.
constexpr int kSortOrder[] = {int(StashSort::Released),   int(StashSort::Added),
                              int(StashSort::Modified),   int(StashSort::LastPlayed),
                              int(StashSort::Rating),     int(StashSort::Plays),
                              int(StashSort::Title),      int(StashSort::Duration),
                              int(StashSort::Resolution), int(StashSort::Size),
                              int(StashSort::CastSize),   int(StashSort::Random)};

int64_t unixNow() { return static_cast<int64_t>(std::time(nullptr)); }

}  // namespace

// A change of the filters: the one before can be had back (Undo), and the
// results start at the top (resultsChanged()).
void StashPages::changeList(Impl& m, const std::function<void(StashList&)>& change) {
  StashMenu& st = state(m);
  StashList list = st.list;
  change(list);
  if (list == st.list) return;
  st.undo = st.list;
  st.list = list;
  resultsChanged(m);
  m.dirty_ = true;
}

// In a full list: from the top once it is left, whichever way; the full
// list itself stays where it is. A place not yet put back was the old
// results'.
void StashPages::resultsChanged(Impl& m) {
  StashMenu& st = state(m);
  st.stale = true;
  st.placePending = false;
  if (!st.full) {
    m.list_.offset = 0;
    m.list_.fraction = 0;
  } else {
    st.scroll = 0;
    st.place = {};
  }
}

StashBrowse::Sources StashPages::sources(const Impl& m) {
  return {m.stash_, m.library_, m.offline_, m.downloads_.shapeGeneration};
}

StashBrowse::Page StashPages::listPage(const Impl& m) {
  return {*m.view_.stash, fixedPerformer(m), fixedStudio(m), m.page_ == Menu::Impl::Page::StashPerformers};
}

void StashPages::showScenes(Impl& m) {
  StashMenu& st = state(m);
  m.showPage(Menu::Impl::Page::StashScenes);
  st.full.reset();
  m.list_.setPosition(st.scroll);
  m.side_.position = st.railPosition;
  st.placePending = true;
}

void StashPages::showOwnScenes(Impl& m) {
  showScenes(m);
  leavePin(m);
}

void StashPages::leaveScenes(Impl& m) {
  StashMenu& st = state(m);
  endRename(m);
  if (!st.full) {
    st.scroll = m.list_.offset + m.list_.fraction;
    st.place = resultsPlace(m);
  }
  st.full.reset();
  st.railPosition = m.side_.position;
}

std::vector<std::string> StashPages::resultPaths(Impl& m) {
  std::vector<std::string> paths;
  if (const StashCatalog* c = catalog(m))
    for (const int i : state(m).result.scenes)
      paths.push_back(stashSceneLocation(c->scenes()[i], m.offline_));
  return paths;
}

// As the last layout showed them: their place, none in a full list.
ListPlace StashPages::resultsPlace(Impl& m) {
  StashMenu& st = state(m);
  if (st.full) return {};
  return m.listPlace(resultPaths(m), st.gallery ? gridColumns(st.resultsX, m.list_.right) : 1);
}

void StashPages::openScenes(Impl& m, const StashList& list) {
  StashMenu& st = state(m);
  if (m.page_ != Menu::Impl::Page::StashScenes) showScenes(m);
  leavePin(m);
  st.full.reset();
  if (st.list != list) {
    st.undo = st.list;
    st.list = list;
    st.stale = true;
  }
  endRename(m);
  m.editing_ = false;
  m.list_.offset = 0;
  m.list_.fraction = 0;
  st.placePending = false;
  m.dirty_ = true;
}

namespace {

StashSavedList savedList(const StashMenu& st, double scroll, double rail, const ListPlace& place) {
  return {st.list, st.undo, scroll, rail, st.fullByName, place};
}

// What showList() and parkList() both put back.
void takeList(StashMenu& st, StashSavedList saved) {
  st.list = std::move(saved.list);
  st.undo = std::move(saved.undo);
  st.fullByName = saved.fullByName;
  st.scroll = saved.scroll;
  st.place = std::move(saved.place);
  st.full.reset();
  st.stale = true;
}

}  // namespace

// Laid out, where the results show; else as they were left (in a full
// list, or not laid out yet since shown).
StashSavedList StashPages::listShown(Impl& m) {
  StashMenu& st = state(m);
  const bool listed = !st.full && !st.placePending;
  return savedList(st, listed ? m.list_.offset + m.list_.fraction : st.scroll, m.side_.position,
                   listed ? resultsPlace(m) : st.place);
}

StashSavedList StashPages::listParked(Impl& m) {
  const StashMenu& st = state(m);
  return savedList(st, st.scroll, st.railPosition, st.place);
}

// Its place put back once laid out.
void StashPages::showList(Impl& m, StashSavedList saved) {
  StashMenu& st = state(m);
  const double scroll = saved.scroll, rail = saved.rail;
  takeList(st, std::move(saved));
  st.placePending = true;
  endRename(m);
  m.editing_ = false;
  m.list_.setPosition(scroll);
  m.side_.position = rail;
  m.dirty_ = true;
}

void StashPages::parkList(Impl& m, StashSavedList saved) {
  StashMenu& st = state(m);
  st.railPosition = saved.rail;
  takeList(st, std::move(saved));
}

bool StashPages::enterList(Impl& m, const std::optional<StashKeptList>& kept, int64_t id) {
  StashMenu& st = state(m);
  st.scenesAside = listParked(m);
  const bool same = kept && kept->id == id;
  if (same) {
    showList(m, kept->saved);
  } else {
    StashSavedList fresh;
    fresh.list.format = st.list.format;
    fresh.fullByName = st.fullByName;
    showList(m, std::move(fresh));
  }
  return same;
}

void StashPages::leaveList(Impl& m, std::optional<StashKeptList>& kept, int64_t id) {
  StashMenu& st = state(m);
  endRename(m);
  if (!st.scenesAside) return;
  kept = StashKeptList{id, listShown(m)};
  parkList(m, std::move(*st.scenesAside));
  st.scenesAside.reset();
}

void StashPages::showFull(Impl& m, StashFull kind, StashLookKind look) {
  StashMenu& st = state(m);
  // A performer's or a studio's page shows the full list in place of its
  // scenes, the Performers page a look's in place of its cards.
  const bool cards = m.page_ == Menu::Impl::Page::StashPerformers && kind == StashFull::Look;
  const bool profile = m.page_ == Page::StashPerformer || m.page_ == Page::StashStudio;
  if (m.page_ != Page::StashScenes && !cards && (!profile || kind == StashFull::Pins))
    showScenes(m);
  if (!st.full) {
    (cards ? st.performers.scroll : st.scroll) = m.list_.offset + m.list_.fraction;
    if (!cards && !st.placePending) st.place = resultsPlace(m);  // else as left, not laid out yet
  }
  st.full = StashBrowse::Full{kind, look, {}};
  st.fullStale = true;
  endRename(m);
  m.editing_ = false;
  m.list_.offset = 0;
  m.list_.fraction = 0;
  m.dirty_ = true;
}

void StashPages::leaveFull(Impl& m) {
  StashMenu& st = state(m);
  st.full.reset();
  endRename(m);
  m.editing_ = false;
  m.list_.setPosition(m.page_ == Menu::Impl::Page::StashPerformers ? st.performers.scroll : st.scroll);
}

int StashPages::pinOfList(const Impl& m) {
  const StashMenu& st = *m.stashMenu_;
  const StashList list = scopedList(m);
  // Older files can contain the same list twice. Prefer the pin opened.
  const auto* shown = st.pinShown();
  if (m.page_ == Page::StashScenes && shown && shown->pin) {
    const int pin = st.pinIndex(*shown->pin);
    if (pin >= 0 && st.pins[pin].list == list) return pin;
  }
  for (size_t i = 0; i < st.pins.size(); ++i)
    if (st.pins[i].list == list) return static_cast<int>(i);
  return -1;
}

// While it is changed, the pin it was opened as; one it then matches wins.
int StashPages::shownPin(const Impl& m) {
  const StashMenu& st = *m.stashMenu_;
  const StashMenu::PinShown* shown = st.pinShown();
  if (m.page_ != Menu::Impl::Page::StashScenes || !shown) return -1;
  const int pin = pinOfList(m);
  return pin >= 0 || !shown->pin ? pin : st.pinIndex(*shown->pin);
}

// A pinned list as it was pinned, in the Scenes page's place: the page's
// own list is put aside until its row in the navigation brings it back, or
// another list opens there (openScenes()).
void StashPages::openPin(Impl& m, const std::string& id) {
  if (!m.stash_) return;
  StashMenu& st = state(m);
  const int pin = st.pinIndex(id);
  if (pin < 0) return;
  if (m.page_ != Menu::Impl::Page::StashScenes) showScenes(m);
  if (StashMenu::PinShown* shown = st.pinShown())
    shown->pin = id;
  else
    st.scenesList = StashMenu::PinShown{id, listShown(m)};
  StashSavedList pinned;
  pinned.list = st.pins[pin].list;
  pinned.fullByName = st.fullByName;
  showList(m, std::move(pinned));
}

void StashPages::leavePin(Impl& m) {
  StashMenu& st = state(m);
  StashMenu::PinShown* shown = st.pinShown();
  if (!shown) return;
  StashSavedList own = std::move(shown->own);
  st.scenesList = StashMenu::OwnScenes{};
  showList(m, std::move(own));
}

// Plays a scene's file, with the results as the list Previous and Next go
// through; shuffled, one of them picked at random, and the player shuffles
// the list from it.
MenuCommand StashPages::open(Impl& m, const std::string& path, bool shuffled) {
  // The results of this catalog, should a new one have come since the layout.
  state(m).refresh(sources(m), listPage(m));
  return play(m, state(m).result.scenes, path, shuffled);
}

MenuCommand StashPages::play(Impl& m, const std::vector<int>& scenes, const std::string& path,
                             bool shuffled) {
  StashMenu& st = state(m);
  const StashCatalog* c = catalog(m);
  if (!c) return {};
  m.played_.list.clear();
  for (const int i : scenes) m.played_.list.push_back(stashSceneLocation(c->scenes()[i], m.offline_));
  m.dropHiddenPlayed();
  if (m.played_.list.empty()) return {};
  m.played_.at = path;
  if (shuffled) {
    std::mt19937_64 random(static_cast<uint64_t>(unixNow()) ^ st.seed++);
    m.played_.at = m.played_.list[random() % m.played_.list.size()];
  }
  return m.openVideo(m.played_.at, shuffled);
}

bool Menu::Impl::listNeighbor(const std::string& path, int step, std::string& next,
                        const PlayOrder& order) {
  next.clear();
  if (played_.list.empty() || path != played_.at) {  // since opened from elsewhere
    played_.list.clear();
    played_.at.clear();
    return false;
  }
  // A card can leave or Show hidden change while a video plays. Keep the saved list intact.
  const bool pinned = played_.from == Page::Library;
  const bool hide = !order.hidden && (pinned || played_.from == Page::Files);
  std::vector<std::string> visible;
  for (const std::string& entry : played_.list)
    if (entry == path || !((pinned && index_->unavailable(entry)) ||
                           (hide && dotName(std::filesystem::path(entry).filename().string()))))
      visible.push_back(entry);
  next = neighborIn(visible, path, step, order);
  if (!next.empty()) played_.at = next;
  return true;
}

StashPages::Button StashPages::actionButton(Impl& m, const std::string& label, StashIcon icon,
                                            std::function<MenuCommand()> action, double x, double y,
                                            double h) {
  const ActionSpace a = actionSpace(h);
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.h = h;
  b.label = label;
  b.fontSize = h < 48 ? kHintSize : kit::kRowSize;
  b.w = m.textWidth(label, b.fontSize, false) + 2 * a.pad + (icon != StashIcon::None ? a.icon + a.gap : 0);
  b.radius = kit::kCorner;
  b.part = PartKind::Stash, b.look = static_cast<int>(StashLook::Action);
  b.stashIcon = static_cast<int>(icon);
  b.action = std::move(action);
  return b;
}

// The header row from x: Filters (latched while the rail shows; hidden,
// how many are active), the title and count (drawScenesHeading()), and at
// the right Shuffle play and pinning.
void StashPages::layoutHeader(Impl& m, double x0) {
  StashMenu& st = state(m);
  const StashStrings& t = strings().stash;
  const double y = kBrowserRowY, h = kBrowserRowH;
  Button filters = actionButton(
      m, t.filters, StashIcon::Filters,
      [&m] {
        StashMenu& s = state(m);
        s.railShown = !s.railShown;
        return MenuCommand{};
      },
      x0, y, h);
  filters.latched = st.railShown;
  filters.tooltip = t.tipFilters;
  const StashCatalog* c = catalog(m);
  const size_t active = c ? st.chips(st.list, *c, fixedPerformer(m)).size() : 0;
  if (active && !st.railShown) filters.badge = std::to_string(active);
  m.buttons_.push_back(filters);
  st.titleX = filters.x + filters.w + kit::kSpaceEdge;

  double right = kContentRight;
  auto add = [&](Button b) {
    b.x = right - b.w;
    right = b.x - kit::kSpaceTight;
    m.buttons_.push_back(b);
  };
  const int selected = pinOfList(m);
  if (selected >= 0) {
    auto currentPin = [&m, kind = st.kind, id = st.pins[selected].id] {
      return m.stash_ && state(m).kind == kind ? state(m).pinIndex(id) : -1;
    };
    add(actionButton(
        m, t.unpin, StashIcon::Pin,
        [&m, currentPin] {
          const int pin = currentPin();
          if (pin < 0) return MenuCommand{};
          StashMenu& s = state(m);
          endRename(m);
          if (auto* p = s.pinShown(); p && (p->pin == s.pins[pin].id || shownPin(m) == pin))
            p->pin.reset();  // stays shown, unpinned: Pin takes it back
          const auto shortcut = s.pins[pin].sidebarId();
          s.pins.erase(s.pins.begin() + pin);
          s.savePins();
          m.navigation_.preferences.forget(mediaServer(s.kind).id(), shortcut);
          return MenuCommand{};
        },
        0, y, h));
    add(actionButton(
        m, t.rename, StashIcon::None,
        [&m, currentPin] {
          if (const int pin = currentPin(); pin >= 0) startRename(m, pin);
          return MenuCommand{};
        },
        0, y, h));
  } else if (c && st.pinState != StashMenu::PinState::Unloaded) {
    add(actionButton(
        m, t.pin, StashIcon::Pin,
        [&m, kind = st.kind] {
          StashMenu& s = state(m);
          if (!m.stash_ || s.kind != kind || s.pinState == StashMenu::PinState::Unloaded ||
              pinOfList(m) >= 0)
            return MenuCommand{};
          const StashList list = scopedList(m);
          s.addPin(stashListName(list, catalog(m)), list);
          // A pinned list changed and pinned anew shows as the new pin; the
          // Scenes page's own list pinned stays the Scenes page.
          if (StashMenu::PinShown* p = s.pinShown(); p && m.page_ == Menu::Impl::Page::StashScenes)
            p->pin = s.pins.back().id;
          return MenuCommand{};
        },
        0, y, h));
    m.buttons_.back().tooltip = t.tipPin;
  }
  if (c && !st.result.scenes.empty()) {
    add(actionButton(
        m, t.shuffle, StashIcon::Shuffle, [&m] { return open(m, "", true); }, 0, y, h));
    m.buttons_.back().tooltip = t.tipShuffle;
  }
  st.titleRight = right + kit::kSpaceTight - kit::kSpaceEdge;
}

// The tools row, as the File explorer's: list or cards, All / VR / 2D with
// their counts, the order, the search, and to the top and to the end.
void StashPages::layoutTools(Impl& m) {
  StashMenu& st = state(m);
  const StashStrings& t = strings().stash;
  const Strings& base = strings();
  const double y = kBrowserToolsY + bandHeight(m);
  auto view = [&m, &st](bool gallery, Menu::Impl::Icon icon, const char* tip) {
    Menu::Impl::ToolPiece p;
    p.icon = icon;
    p.tooltip = tip;
    p.chosen = st.gallery == gallery;
    p.action = [&m, gallery] {
      StashMenu& s = state(m);
      if (s.gallery == gallery) return MenuCommand{};
      s.gallery = gallery;
      m.list_.offset = 0;
      m.list_.fraction = 0;
      return MenuCommand{};
    };
    return p;
  };
  double x = m.toolsWell(kContentLeft, y,
                         {view(false, Menu::Impl::Icon::List, base.tipList),
                          view(true, Menu::Impl::Icon::Grid, base.tipGallery)}) +
             kColumnGap;
  // All / VR / 2D with their counts; kept in the settings. Never a choice
  // that shows nothing.
  std::vector<Menu::Impl::ToolPiece> formats;
  for (int f = 0; f < 3; ++f) {
    Menu::Impl::ToolPiece p;
    p.label = t.formats[f];
    if (catalog(m)) p.count = stashNumber(st.result.formats[f]);
    p.chosen = static_cast<int>(st.list.format) == f;
    p.disabled = catalog(m) && st.result.formats[f] == 0 && !p.chosen;
    p.action = [&m, f] {
      StashMenu& s = state(m);
      if (s.list.format != static_cast<StashFormat>(f)) {
        s.list.format = static_cast<StashFormat>(f);
        resultsChanged(m);
      }
      MenuCommand c;
      c.type = MenuCommand::SetStashFormat;
      c.value = f;
      return c;
    };
    formats.push_back(std::move(p));
  }
  x = m.toolsWell(x, y, formats) + kColumnGap;
  x = layoutSort(
      m, x, t.sortFields, std::size(t.sortFields), static_cast<int>(st.list.sort),
      st.list.sort == StashSort::Random ? -1 : st.list.descending,
      [&m](int f) {
        StashMenu& s = state(m);
        const StashSort sort = static_cast<StashSort>(f);
        // Random shuffles again each time it is chosen.
        if (s.list.sort != sort || sort == StashSort::Random) {
          // A–Z for titles, else the most (newest, longest …) first.
          if (s.list.sort != sort) s.list.descending = sort != StashSort::Title;
          if (sort == StashSort::Random) s.seed = static_cast<uint64_t>(unixNow());
          s.list.sort = sort;
          resultsChanged(m);
        }
        if (m.page_ != Menu::Impl::Page::StashScenes) return MenuCommand{};
        return MenuCommand{MenuCommand::SetStashScenesSort, double(s.list.descending),
                           kStashSortNames[static_cast<int>(s.list.sort)]};
      },
      [&m] {
        StashMenu& s = state(m);
        s.list.descending = !s.list.descending;
        resultsChanged(m);
        if (m.page_ != Menu::Impl::Page::StashScenes) return MenuCommand{};
        return MenuCommand{MenuCommand::SetStashScenesSort, double(s.list.descending),
                           kStashSortNames[static_cast<int>(s.list.sort)]};
      },
      kSortOrder);
  layoutSearch(m, x, layoutJumps(m), st.list.text, t.searchScenes, StashMenu::Typing::Search);
}

// The tools row's "Sort by" from x (Menu::toolsSort()): its fields in
// `order` (null: as listed); `descending` -1 offers no direction. Returns
// where the next part goes.
double StashPages::layoutSort(Impl& m, double x, const char* const* fields, int count, int chosen,
                              int descending, std::function<MenuCommand(int)> choose,
                              std::function<MenuCommand()> turn, const int* order) {
  std::vector<Menu::Impl::SortField> list;
  int at = 0;
  for (int i = 0; i < count; ++i) {
    const int f = order ? order[i] : i;
    if (f == chosen) at = i;
    list.push_back({fields[f], [f, choose] { return choose(f); }});
  }
  return m.toolsSort(x, kBrowserToolsY + bandHeight(m), list, at, descending < 0 ? -1 : !descending,
                     strings().stash.tipTurnOrder, std::move(turn));
}

// To the top and to the end at the tools row's right end; returns where
// the search ends.
double StashPages::layoutJumps(Impl& m) {
  return m.toolsJumps(
      kBrowserToolsY + bandHeight(m),
      [&m] {
        m.list_.offset = 0;
        m.list_.fraction = 0;
        return MenuCommand{};
      },
      [&m] {
        m.list_.offset = 1 << 30;  // clamped to the last page by the layout
        return MenuCommand{};
      });
}

// The tools row's search from x to right, found as you type with the
// keyboard: `typing` says what it types into.
void StashPages::layoutSearch(Impl& m, double x, double right, const std::string& text,
                              const char* hint, StashMenu::Typing typing) {
  m.toolsSearch(
      x, kBrowserToolsY + bandHeight(m), right, text, hint,
      m.editing_ && state(m).typing == typing,
      [&m, typing] {
        endRename(m);
        state(m).typing = typing;
        m.editing_ = true;
        return MenuCommand{};
      },
      [&m, typing] {
        endRename(m);
        state(m).typing = typing;
        setText(m, "");
        return MenuCommand{};
      });
}

// The rail at the left, then in the rest the chips and the results (or a
// full list), the File explorer's list or cards.
void StashPages::layoutResults(Impl& m, double top, double right) {
  StashMenu& st = state(m);
  // A pin being renamed that the list no longer is (its filters changed)
  // keeps the name typed: the heading and Unpin go with the list's own.
  if (st.renaming && pinOfList(m) != *st.renaming) endRename(m);
  const bool editing = m.editingFilter();
  const double bottom = editing ? kKeyboardY - 16 : kListBottom;
  double resultsX = kContentLeft;
  if (st.railShown && catalog(m)) {
    layoutRail(m, st.rail, st.railHeight, top, bottom);
    resultsX = kContentLeft + kRailW + kRailGap;
  }
  m.list_.left = resultsX;
  m.list_.right = right + kListRightPad;
  m.listShowsFolder_ = false;
  m.listColumns_ = false;
  m.list_.bottom = bottom;
  m.list_.top = top;
  st.resultsX = resultsX;
  st.resultsTop = layoutChips(m, resultsX, right, top);
  double notHereY = st.resultsTop + 20;
  st.notHere = catalog(m) && !st.full &&
               layoutNotHere(m, resultsX + 24, notHereY, right - resultsX - 48);
  if (catalog(m) && !st.notHere) {
    if (st.placePending && !st.full) {
      st.placePending = false;
      if (!st.place.path.empty())
        m.scrollToPlace(st.place, resultPaths(m),
                        st.gallery ? gridColumns(resultsX, m.list_.right) : 1);
    }
    if (st.full)
      layoutFull(m, resultsX, st.resultsTop);
    else if (st.gallery)
      layoutGrid(m, resultsX, st.resultsTop);
    else
      layoutList(m, resultsX, st.resultsTop);
  }
  // A page's own pictures the results didn't ask for with their covers (a
  // full list shows).
  std::vector<ImageCache::Request> pictures = m.stashCovers_->takeFirst();
  if (!pictures.empty()) m.stash_->images().want(pictures);
  if (editing) m.layoutKeyboard();
}

// The header row, the tools row, then the rail and the results.
void StashPages::layoutScenes(Impl& m) {
  state(m).refresh(sources(m), listPage(m));
  layoutResults(m, kGridTop, kContentRight);
  layoutHeader(m, kContentLeft);
  layoutTools(m);
}

// Over everything but the buttons: the title and count, the full list's
// title, and what an empty page means.
void StashPages::drawScenesHeading(const Impl& m, cairo_t* cr) {
  const StashMenu& st = *m.stashMenu_;
  const StashStrings& t = strings().stash;
  const Palette& pal = m.palette();
  const StashCatalog* c = catalog(m);
  std::string heading = m.page_ == Menu::Impl::Page::StashPerformer ? performerTitle(m) : t.scenes;
  const int studio = c && fixedStudio(m) ? c->studioById(fixedStudio(m)) : -1;
  if (studio >= 0) heading = c->studios()[studio].name;
  // A pinned list keeps its name while changed.
  const int pin = m.page_ == Page::StashScenes && st.pinShown() ? shownPin(m) : pinOfList(m);
  if (pin >= 0) heading = st.pins[pin].name;
  if (st.renaming) {  // being renamed: as typed
    heading = st.pins[*st.renaming].name;
    heading.insert(heading == m.filterText() ? m.cursorAt() : heading.size(), "▏");
  }
  // The title as a page's, how many after it while there is room.
  constexpr int countSize = 23;
  std::string count;
  if (c) {
    const long shown = static_cast<long>(st.result.scenes.size());
    const long all = st.result.formats[static_cast<int>(st.list.format)];
    count = shown == all ? stashScenes(shown)
                         : stashPrinted(t.countOf, stashNumber(shown), stashNumber(all));
  }
  const double x = st.titleX, room = st.titleRight - x;
  const double countW = count.empty() ? 0 : m.textWidth(count, countSize, false) + kit::kSpaceEdge;
  const double titleW = std::min(m.textWidth(heading, kit::kTitleSize, true) + 4,
                                 std::max(std::min(room, 200.0), room - countW));
  m.drawText(cr, heading, x, kBrowserRowY, titleW, kBrowserRowH, kit::kTitleSize, true, false,
             pal.text.r, pal.text.g, pal.text.b);
  if (!count.empty() && titleW + countW <= room)
    m.drawText(cr, count, x + titleW + kit::kSpaceEdge, kBrowserRowY, countW, kBrowserRowH, countSize,
               false, false, pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a);
  if (!c)
    drawWaiting(m, cr, st.resultsX + 24, st.resultsTop + 20, kContentRight - st.resultsX - 48);
  else if (!st.full && st.result.scenes.empty() && !st.notHere)
    m.drawEmptyPage(cr, Menu::Impl::Icon::Film, t.noScenes);
  drawFullHeading(m, cr);
}
