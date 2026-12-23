// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_style.h"

#include "menu_list_parts.h"
#include "menu_stash.h"
#include "menu_stash_scenes.h"

#include <algorithm>
#include <cctype>

// The Scenes page's filters (menu_stash_scenes.cpp): what the browsing's
// rows do (StashBrowse::Host), the rail at the left with its sections being
// edited, the active filters as chips, and a full list in place of the
// results. A performer's and a studio's pages and the Performers page use
// them too.

using namespace scenes_page;

namespace {

constexpr double kRowStep = kStashRowStep, kRowBox = 50;  // facet rows (rail and full lists)
constexpr double kLineGrow = kStashLineGrow;   // ... and each wrapped line, editing the rail
constexpr double kExcludeW = kRowBox;          // ... and their ⊘ target
constexpr double kChipH = kListHeaderH;
constexpr double kResultsGap = kit::kSpaceTight;  // under the chips

}  // namespace

void StashPages::editSections(Impl& m, bool on) {
  StashMenu& st = state(m);
  st.editSections = on;
  st.stale = true;
  m.side_.position = 0;
  m.dirty_ = true;
}

StashBrowse::Host StashPages::browseHost(Impl& m) {
  StashBrowse::Host h;
  h.catalog = [&m] { return catalog(m); };
  h.changeList = [&m](const std::function<void(StashList&)>& f) { changeList(m, f); };
  h.changePerformers = [&m](const std::function<void(StashPerformerChoice&)>& f) {
    changePerformers(m, f);
  };
  h.showFull = [&m](StashFull full, StashLookKind look) { showFull(m, full, look); };
  h.editSections = [&m](bool on) { editSections(m, on); };
  h.openPin = [&m](const std::string& id) { openPin(m, id); };
  // Two lines for a label too wide beside its switch and moves (as layoutRail
  // and the switch row lay them out).
  h.switchLines = [&m](const std::string& label, double indent) {
    const double w = kRailW - 14 - indent - 2 * (kRowBox + kit::kSpacePiece) - 88;
    return m.textWidth(label, Menu::Impl::kTextSize, false) > w ? 2 : 1;
  };
  return h;
}

StashPages::Button StashPages::facetButton(Impl& m, const std::string& label,
                                           const std::string& count, int state,
                                           std::function<void()> include, double x, double y,
                                           double w, double h) {
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = h;
  b.label = label;
  b.size = count;
  b.latched = state == 1;
  b.dim = state == 2;  // left out
  b.bare = true;
  b.radius = kit::kCorner;
  b.part = PartKind::Stash, b.look = static_cast<int>(StashLook::Facet);
  b.action = [include] {
    include();
    return MenuCommand{};
  };
  const double countW = count.empty() ? 0 : m.textWidth(count, kCountSize, false) + kit::kSpace;
  if (m.textWidth(label, kit::kRowSize, false) > w - 2 * kit::kSpace - countW - (b.dim ? 32 : 0))
    b.tooltip = label;
  return b;
}

StashPages::Button StashPages::excludeButton(Impl&, int state, std::function<void()> exclude,
                                             double x, double y, double w, double h) {
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = h;
  b.on = state == 2;
  b.bare = true;
  b.dangerHover = true;
  b.radius = kit::kCorner;
  b.part = PartKind::Stash, b.look = static_cast<int>(StashLook::Exclude);
  b.tooltip = strings().stash.tipExclude;
  b.action = [exclude] {
    exclude();
    return MenuCommand{};
  };
  return b;
}

// The active filters, included latched and left out red with ⊘: tapping
// one takes it away; Undo brings back what the last change took, Clear all
// takes all. Those that don't fit on the line are counted. Returns where
// the results start.
double StashPages::layoutChips(Impl& m, double x, double right, double y) {
  StashMenu& st = state(m);
  const StashStrings& t = strings().stash;
  const StashCatalog* c = catalog(m);
  const double h = kChipH;
  if (st.undo) {
    Button undo = actionButton(
        m, t.undo, StashIcon::Undo,
        [&m] {
          StashMenu& s = state(m);
          if (!s.undo) return MenuCommand{};
          std::swap(s.list, *s.undo);
          s.undo.reset();
          resultsChanged(m);
          return MenuCommand{};
        },
        x, y, h);
    undo.bare = true;
    m.buttons_.push_back(undo);
    x += undo.w + kit::kSpaceTight;
  }
  const std::vector<StashChip> chips =
      c ? st.chips(st.list, *c, fixedPerformer(m)) : std::vector<StashChip>{};
  if (chips.empty()) {
    m.addLabel(x + kit::kSpace, y, right - x - kit::kSpace, h, t.noFilters, kHintSize, true);
    return y + h + kResultsGap;
  }
  Button clear = actionButton(
      m, t.clearAll, StashIcon::None,
      [&m] {
        changeList(m, [fixed = fixedPerformer(m)](StashList& l) {
          StashList cleared;
          cleared.format = l.format;
          cleared.sort = l.sort;
          cleared.descending = l.descending;
          if (fixed) cleared.performers = {fixed};
          l = cleared;
        });
        return MenuCommand{};
      },
      0, y, h);
  clear.bare = true;
  clear.x = right - clear.w;
  m.buttons_.push_back(clear);
  const double end = clear.x - kit::kSpaceTight;
  constexpr int size = kHintSize;
  for (size_t i = 0; i < chips.size(); ++i) {
    const StashChip& chip = chips[i];
    const double w =
        std::min(420.0, m.textWidth(chip.label, size, false) + 2 * kit::kSpace + (chip.out ? 30 : 0));
    const std::string more = stashPrinted(t.moreChips, static_cast<int>(chips.size() - i));
    const double moreW = i + 1 < chips.size() ? m.textWidth(more, size, false) + kit::kSpace : 0;
    if (x + w + moreW > end) {
      m.addLabel(x + kit::kSpaceTight, y, end - x, h, more, size, true);
      break;
    }
    Button b;
    b.panel = kBrowser;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = h;
    b.label = chip.label;
    b.fontSize = size;
    b.dim = chip.out;
    b.latched = !chip.out;
    b.bare = true;
    b.radius = h / 2;
    b.part = PartKind::Stash, b.look = static_cast<int>(StashLook::Chip);
    const auto remove = chip.remove;
    b.action = [&m, remove] {
      changeList(m, remove);
      return MenuCommand{};
    };
    b.tooltip = stashPrinted(t.tipRemoveFilter, chip.label);
    m.buttons_.push_back(b);
    x += w + kit::kSpaceTight;
  }
  return y + h + kResultsGap;
}

// The rail's lines that show, in the side column (which scrolls on its own).
void StashPages::layoutRail(Impl& m, const std::vector<StashRailLine>& rail, double height,
                            double top, double bottom) {
  const StashStrings& t = strings().stash;
  const double x = kContentLeft;
  Menu::Impl::SideColumn& side = m.side_;
  side.x = x;
  side.y = top;
  side.w = kRailW;
  side.h = bottom - top;
  side.max = std::max(0.0, height - side.h);
  side.position = std::clamp(side.position, 0.0, side.max);
  const double rowW = kRailW - 14;  // clear of its scroll mark
  double y = top - side.position;
  for (const StashRailLine& l : rail) {
    const double y0 = y;
    y += l.height;
    if (y < top || y0 > bottom) continue;
    switch (l.kind) {
      case StashRailLine::Heading: {
        // As a group's title, in line with the rows' names; with two or
        // more chosen, All of / Any of in a small well at its right.
        constexpr double h = kListHeaderH;
        Button b;
        b.panel = kBrowser;
        b.label = l.label;
        b.part = PartKind::List, b.look = static_cast<int>(ListLook::Heading);
        b.bare = true;
        b.dimInk = true;
        b.x = x + kit::kSpace - 12;
        b.y = y0 + kit::kSpaceTight;
        b.w = std::min(rowW, m.textWidth(l.label, kit::kGroupTitleSize, true) + 24);
        b.h = h;
        b.side = true;
        m.buttons_.push_back(b);
        if (l.allOf) {
          std::vector<Menu::Impl::ToolPiece> modes;
          for (int all = 0; all < 2; ++all) {
            Menu::Impl::ToolPiece p;
            p.label = all ? t.allOf : t.anyOf;
            p.tooltip = t.tipMatch[all];
            p.chosen = *l.allOf == (all == 1);
            p.action = [setAll = l.setAll, all] {
              setAll(all == 1);
              return MenuCommand{};
            };
            modes.push_back(std::move(p));
          }
          const size_t first = m.buttons_.size();
          m.toolsWell(x + rowW - m.toolsWellWidth(modes), y0 + kit::kSpaceTight, modes, h);
          for (size_t i = first; i < m.buttons_.size(); ++i) m.buttons_[i].side = true;
        }
        break;
      }
      case StashRailLine::Sub:
        m.addLabel(x + kit::kSpace, y0 + 4, rowW - kit::kSpace, l.height - 4, l.label, kHintSize, true)
            .side = true;
        break;
      case StashRailLine::Note:
        m.addLabel(x + kit::kSpace, y0 + 6, rowW - kit::kSpace, 0, l.label, kHintSize, true, 2).side =
            true;
        break;
      case StashRailLine::Gap:
        break;
      case StashRailLine::Link: {
        Button b;
        b.panel = kBrowser;
        b.x = x;
        b.y = y0;
        b.w = rowW;
        b.h = kRowBox;
        b.label = l.label;
        b.bare = true;
        b.radius = kit::kCorner;
        b.side = true;
        b.part = PartKind::Stash, b.look = static_cast<int>(StashLook::Link);
        const auto include = l.include;
        b.action = l.command ? l.command : [include] {
          include();
          return MenuCommand{};
        };
        m.buttons_.push_back(b);
        break;
      }
      case StashRailLine::Row: {
        if (l.command) {  // a section or subgroup, while editing the rail
          const double moveW = kRowBox, gap = kit::kSpacePiece;
          const double indent = l.subgroup ? 12 : 0;  // as the rail's Sub labels
          const double w = rowW - indent - 2 * (moveW + gap);
          const double grow = (l.lines - 1) * kLineGrow;
          Button& row = m.addSwitch(x + indent, y0, w, kRowBox + grow, l.label, l.state == 1, l.command);
          row.disabled = l.inactive;
          row.side = true;
          row.lines = l.lines;
          double mx = x + indent + w + gap;
          for (const auto& [move, icon, tip] :
               {std::tuple{l.up, Menu::Impl::Icon::MoveUp, t.tipMoveUp},
                std::tuple{l.down, Menu::Impl::Icon::MoveDown, t.tipMoveDown}}) {
            if (move) {
              Button& b = m.addRound(icon, tip, move, mx, y0 + grow / 2, moveW);
              b.panel = kBrowser;
              b.bare = true;
              b.radius = kit::kCorner;
              b.side = true;
              b.disabled = l.inactive;
            }
            mx += moveW + gap;
          }
          break;
        }
        const double w = l.exclude ? rowW - kExcludeW - kit::kSpacePiece : rowW;
        Button b = facetButton(m, l.label, l.count, l.state, l.include, x, y0, w, kRowBox);
        if (b.tooltip.empty()) b.tooltip = t.tipFilter;
        b.side = true;
        m.buttons_.push_back(b);
        if (l.exclude) {
          Button ex = excludeButton(m, l.state, l.exclude, x + w + kit::kSpacePiece, y0, kExcludeW,
                                    kRowBox);
          ex.side = true;
          m.buttons_.push_back(ex);
        }
        break;
      }
    }
  }
}

namespace {

std::string fullTitle(const StashMenu& st, bool cards) {
  const StashStrings& t = strings().stash;
  const StashBrowse::Full& full = *st.full;
  if (full.kind == StashFull::Pins) return t.pins;
  const int kind = full.kind == StashFull::Performers ? 0
                   : full.kind == StashFull::Tags     ? 1
                   : full.kind == StashFull::Studios  ? 2
                                                    : -1;
  const std::string what = kind >= 0 ? t.sections[kind]
                           : full.kind == StashFull::Look
                               ? stashLookHeading(static_cast<int>(full.look))
                               : t.released;
  int n = 0;
  for (const auto& r : st.fullRows) n += r.state != 2;
  return stashPrinted(cards ? t.fullTitlePerformers : t.fullTitle, what, stashNumber(n));
}

}  // namespace

// A full list in place of the results: its tools row (Back, its title, its
// order and search), a row of letters while A–Z, then its rows in two
// columns.
void StashPages::layoutFull(Impl& m, double x0, double top) {
  StashMenu& st = state(m);
  const StashStrings& t = strings().stash;
  if (st.fullStale) st.buildFull(sources(m), listPage(m), st.performers);
  const StashBrowse::Full& full = *st.full;
  const double right = m.list_.right - kListRightPad;  // the page's, or a performer's profile's left
  const double h = kBrowserToolsH;
  const bool cards = m.page_ == Menu::Impl::Page::StashPerformers;  // in place of its cards
  Button back = actionButton(
      m, cards ? t.backToPerformers : t.back, StashIcon::Back,
      [&m] {
        leaveFull(m);
        return MenuCommand{};
      },
      x0, top, h);
  m.buttons_.push_back(back);
  st.fullTitleX = back.x + back.w + kit::kSpaceEdge;
  double listTop = top + h + kit::kSpace;
  const bool searchable = full.kind != StashFull::Pins;
  st.fullTitleRight = right;
  if (searchable) {
    // Most first or A–Z in a well; years: one button, newest or oldest
    // first, that turns it around.
    const bool years = full.kind == StashFull::Years;
    auto order = [&m, years](int byName) {
      return [&m, byName, years] {
        StashMenu& s = state(m);
        s.fullByName = years ? !s.fullByName : byName == 1;
        s.fullStale = true;
        m.list_.offset = 0;
        m.list_.fraction = 0;
        return MenuCommand{};
      };
    };
    std::vector<Menu::Impl::ToolPiece> orders;
    Button flip;
    double sortW = 0;
    if (years) {
      flip = actionButton(m, t.yearOrder[st.fullByName ? 1 : 0], StashIcon::None, order(1), 0, 0, h);
      flip.tooltip = t.tipYearSort;
      sortW = flip.w;
    } else {
      for (int byName = 0; byName <= 1; ++byName) {
        Menu::Impl::ToolPiece p;
        p.label = byName ? t.alphabetical : t.byCount;
        p.tooltip = t.tipFullSort[byName];
        p.chosen = st.fullByName == (byName == 1);
        p.action = order(byName);
        orders.push_back(std::move(p));
      }
      sortW = m.toolsWellWidth(orders);
    }
    double x = right - 420 - kColumnGap - sortW;
    double toolsY = top;
    st.fullTitleRight = x - kit::kSpaceEdge;
    // Allow long titles to ellipsize, but reserve enough space to read one.
    // On a narrow pane, the tools lead a second row and search fills it.
    const double titleW = std::min(240.0, m.textWidth(fullTitle(st, cards), kit::kRowSize, true));
    if (st.fullTitleRight - st.fullTitleX < titleW) {
      x = x0;
      toolsY = listTop;
      listTop += h + kit::kSpace;
      st.fullTitleRight = right;
    }
    if (years) {
      flip.x = x;
      flip.y = toolsY;
      m.buttons_.push_back(flip);
    } else {
      m.toolsWell(x, toolsY, orders);
    }

    // Its own search, as the tools row's (which has the page's search).
    const int kind = full.kind == StashFull::Performers ? 0
                     : full.kind == StashFull::Tags     ? 1
                     : full.kind == StashFull::Studios  ? 2
                                                      : 3;
    const char* hint = full.kind == StashFull::Look ? t.findLooks[static_cast<int>(full.look)]
                                                  : t.find[kind];
    m.toolsSearch(
        x + sortW + kColumnGap, toolsY, right, full.search, hint,
        m.editing_ && st.typing == StashMenu::Typing::FullSearch,
        [&m] {
          endRename(m);
          state(m).typing = StashMenu::Typing::FullSearch;
          m.editing_ = true;
          return MenuCommand{};
        },
        [&m] {
          endRename(m);
          state(m).typing = StashMenu::Typing::FullSearch;
          setText(m, "");
          return MenuCommand{};
        });
  }
  const int columns = 2;
  // A–Z: the letters the list has, in a well; one scrolls to its first row.
  if (st.fullByName && full.kind != StashFull::Years && full.kind != StashFull::Pins) {
    std::vector<std::pair<std::string, int>> letters;  // letter, first row
    for (size_t i = 0; i < st.fullRows.size(); ++i) {
      if (st.fullRows[i].state) continue;
      const unsigned char first = st.fullRows[i].label.empty() ? '#' : st.fullRows[i].label[0];
      const std::string letter =
          std::isalpha(first) ? std::string(1, static_cast<char>(std::toupper(first))) : "#";
      if (letters.empty() || letters.back().first != letter)
        if (std::none_of(letters.begin(), letters.end(),
                         [&](const auto& l) { return l.first == letter; }))
          letters.emplace_back(letter, static_cast<int>(i));
    }
    constexpr double in = kit::kSpacePiece, wellH = 48;
    const size_t n = std::max<size_t>(1, letters.size());
    const double w = std::min(kViewPieceW, (right - x0 - in) / n - in);
    Button well;
    well.panel = kBrowser;
    well.well = true;
    well.x = x0;
    well.y = listTop;
    well.w = in + n * (w + in);
    well.h = wellH;
    well.radius = kit::kCorner;
    m.buttons_.push_back(well);
    double lx = x0 + in;
    for (const auto& [letter, row] : letters) {
      Button b = m.textButton(letter, Menu::Impl::Icon::None, [&m, row = row] {
        m.list_.offset = row / columns;
        m.list_.fraction = 0;
        return MenuCommand{};
      });
      b.panel = kBrowser;
      b.piece = true;
      b.x = lx;
      b.y = listTop + in;
      b.w = w;
      b.h = wellH - 2 * in;
      b.radius = kit::kPieceCorner;
      b.fontSize = kit::kWellSize;
      b.tooltip = t.tipJumpLetter;
      m.buttons_.push_back(b);
      lx += w + in;
    }
    listTop += wellH + kit::kSpace;
  }

  const std::vector<StashMenu::FullRow>& rows = st.fullRows;
  m.list_.top = listTop;
  int first, end;
  m.gridRows(static_cast<int>(rows.size()), columns, kRowStep, first, end);
  const double cellW = m.gridCellWidth(x0, columns, kit::kSpace);
  for (int i = first; i < end; ++i) {
    const StashMenu::FullRow& r = rows[i];
    const double cx = x0 + (i % columns) * (cellW + kit::kSpace);
    const double cy = listTop + (i / columns - m.list_.offset - m.list_.fraction) * kRowStep;
    const double w = r.exclude ? cellW - kExcludeW - kit::kSpacePiece : cellW;
    Button b = facetButton(m, r.label, r.count, r.state, r.include, cx, cy, w, kRowBox);
    if (full.kind != StashFull::Pins && b.tooltip.empty()) b.tooltip = t.tipFilter;
    b.scrolls = true;
    m.buttons_.push_back(b);
    if (r.exclude) {
      Button ex = excludeButton(m, r.state, r.exclude, cx + w + kit::kSpacePiece, cy, kExcludeW, kRowBox);
      ex.scrolls = true;
      m.buttons_.push_back(ex);
    }
  }
  m.addScrollbar();
}

void StashPages::drawFullHeading(const Impl& m, cairo_t* cr) {
  const StashMenu& st = *m.stashMenu_;
  if (!catalog(m) || !st.full) return;
  const StashStrings& t = strings().stash;
  const Palette& pal = m.palette();
  const std::string title = fullTitle(st, m.page_ == Menu::Impl::Page::StashPerformers);
  m.drawText(cr, title, st.fullTitleX, st.resultsTop, st.fullTitleRight - st.fullTitleX,
             kBrowserToolsH, kit::kRowSize, true, false, pal.text.r, pal.text.g, pal.text.b);
  if (st.fullRows.empty() && !st.full->search.empty())
    m.drawEmptyPage(cr, Menu::Impl::Icon::Search, stashPrinted(t.noMatches, st.full->search));
}
