// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_movietv_settings.h"
#include "menu_stash.h"
#include "menu_style.h"

#include <algorithm>
#include <cmath>

namespace {

using Mode = MovieTvFilter::Mode;

template <class Item>
std::string name(const MovieTvStrings& t, const Item& item) {
  return item.label ? t.*item.label : item.title;
}

const std::vector<std::string>& selected(const MovieTvList& list, const MovieTvFilter& filter) {
  static const std::vector<std::string> none;
  const auto& selections = list.query().filters;
  const auto it = selections.find(filter.id);
  return it == selections.end() ? none : it->second;
}

std::string summary(const MovieTvStrings& t, const MovieTvStack::Grid& grid, const MovieTvFilter& filter) {
  const auto& ids = selected(grid.list, filter);
  if (ids.empty()) return {};
  if (filter.mode == Mode::Toggle) return name(t, filter);
  const auto& choices = grid.filters.choices(filter);
  std::string text;
  for (const auto& id : ids) {
    const auto it = std::find_if(choices.begin(), choices.end(), [&](const auto& c) { return c.id == id; });
    if (it == choices.end()) return std::to_string(ids.size());
    if (!text.empty()) text += ", ";
    text += name(t, *it);
  }
  return text;
}

}  // namespace

struct Menu::Impl::MovieTvPages::FilterLayout {
  // popupBox() pads browser popups by 12. Keep the footer in place when a
  // press first reveals Clear, and lay out only whole, clickable rows.
  static constexpr double kPad = 12, kKinds = 448, kChoice = 288;
  static constexpr double kStep = strip::kListItemH + kit::kSpacePiece;
  static constexpr double kValues = 2 * kChoice + kit::kSpacePiece;
  static constexpr double kTop = kBrowserToolsY + kBrowserToolsH + kit::kSpaceTight + kPad;
  static constexpr double kFoot = kBrowserToolsH + kit::kSpaceTight;
  static constexpr int kMaxRows = int((kListBottom - kPad - kTop - kFoot) / kStep);
  static constexpr int kTypingRows = int((kKeyboardY - kPad - kTop - kFoot) / kStep);

  struct Column {
    double x, width;
    int count, shown;
    double& row;
    double top = kTop;

    int first() const { return int(std::round(row)); }
    int end() const { return std::min(count, first() + shown); }
    double limit() const { return std::max(0, count - shown); }
    double right() const { return x + width + (limit() ? kScrollbarW : 0); }
    double height() const { return shown * kStep - kit::kSpacePiece; }
    double thumb() const { return std::max(kScrollThumbMin, height() * shown / count); }
    double at(double y) const { return limit() * (y - top - thumb() / 2) / (height() - thumb()); }
  };

  Impl& m;
  MovieTvStack::Grid& grid;
  const MovieTvStrings& t = m.text().movieTv;
  const MovieTvFilter* current = grid.filters.current(grid.list);
  const bool searchable = current && grid.filters.choices(*current).size() > 16;
  const bool typing = searchable && m.editingFilter();
  const int rows = typing ? kTypingRows : std::clamp(int(grid.list.filters().size()), 8, kMaxRows);
  const double height = rows * kStep + kFoot;
  Column kinds, values;

  FilterLayout(Impl& menu, MovieTvStack::Grid& g, double left)
      : m(menu), grid(g),
        kinds{left, kKinds, int(g.list.filters().size()), rows, g.filters.filterRow},
        values{kinds.right() + 2 * kit::kSpaceTight + kNavRuleH, kValues,
               current ? int((g.filters.visible(*current).size() + 1) / 2) : 0,
               rows + (searchable ? 0 : 1), g.filters.choiceRow, kTop + (searchable ? kFoot : 0)} {
    kinds.row = std::clamp(kinds.row, 0.0, kinds.limit());
    values.row = std::clamp(values.row, 0.0, values.limit());
  }

  static void restart(Impl& m, MovieTvStack::Grid& grid) {
    grid.forward = true;
    grid.landed.reset();
    grid.scroll = state(m).stack.top().position = 0;
    changed(m);
    m.openList_.open(Dropdown::Filters);
  }

  auto press(const MovieTvFilter& filter, std::optional<std::string> choice = {}) {
    return [&m = m, id = filter.id, choice = std::move(choice)] {
      auto& grid = std::get<MovieTvStack::Grid>(state(m).stack.top().screen);
      if (m.editing_) stopEditing(m);
      if (grid.filters.press(grid.list, id, choice)) restart(m, grid);
      return MenuCommand{};
    };
  }

  Button& item(double x, double y, double w, const std::string& label, std::function<MenuCommand()> action) {
    Button b;
    b.panel = kBrowser;
    b.popup = true;
    b.part = PartKind::ListItem;
    b.radius = kit::kCorner;
    b.fontSize = kit::kRowSize;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = strip::kListItemH;
    b.label = label;
    b.action = std::move(action);
    m.buttons_.push_back(std::move(b));
    return m.buttons_.back();
  }

  void kind(const MovieTvFilter& filter, double y) {
    const auto title = name(t, filter);
    if (filter.mode == Mode::Toggle) {
      auto& b = item(kinds.x, y, kKinds, title, press(filter));
      b.part = PartKind::Toggle;
      b.on = !selected(grid.list, filter).empty();
      if (m.textWidth(title, b.fontSize, false) > kKinds - 3 * kit::kSpace - kit::kSwitchW) b.tooltip = title;
      return;
    }

    // One target across the label, choice summary and chevron. The summary
    // has its own clipped box: ListItem's normal detail must fit in full.
    const auto detail = summary(t, grid, filter);
    const double arrow = kinds.x + kKinds - 2 * kit::kSpace - strip::kTabIcon;
    const double available = arrow - kinds.x - kit::kSpace;
    const double titleW = m.textWidth(title, kit::kRowSize, false);
    const double subW = m.textWidth(detail, strip::kListSubSize, false);
    const double room = std::min(subW, std::clamp(available - titleW - kit::kSpace, 88.0, 224.0));
    const double labelW = available - (room ? room + kit::kSpace : 0);
    auto& b = item(kinds.x, y, kKinds, title, press(filter));
    b.part = PartKind::List;
    b.look = static_cast<int>(ListLook::None);
    b.piece = b.selected = &filter == current;
    if (titleW > labelW || subW > room) b.tooltip = detail.empty() ? title : title + "\n" + detail;
    m.addLabel(kinds.x + kit::kSpace, y, labelW, b.h, title, kit::kRowSize).popup = true;
    if (!detail.empty()) {
      auto& sub = item(arrow - room - kit::kSpace, y, room + 2 * kit::kSpace, detail, {});
      sub.bare = sub.on = true;
      sub.fontSize = strip::kListSubSize;
    }
    item(arrow, y, kinds.x + kKinds - arrow, {}, {}).icon = Icon::Chevron;
  }

  void choices() {
    const auto& picker = grid.filters;
    const auto& options = picker.visible(*current);
    if (searchable) {
      const auto first = m.buttons_.size();
      const int row = int(current - grid.list.filters().data());
      m.toolsSearch(values.x, kTop, values.x + kValues, picker.search(), t.search, typing,
          [&m = m, row] {
            // Reveal the selected filter when the keyboard takes the lower rows.
            auto& filters = std::get<MovieTvStack::Grid>(state(m).stack.top().screen).filters;
            filters.filterRow = std::clamp(filters.filterRow, double(row + 1 - kTypingRows), double(row));
            m.cursor_ = {};
            m.editing_ = m.dirty_ = true;
            return MenuCommand{};
          },
          [&m = m] {
            setText(m, {});
            return MenuCommand{};
          });
      for (size_t i = first; i < m.buttons_.size(); ++i) {
        auto& b = m.buttons_[i];
        b.popup = true;
        if (b.field) b.raised = true;
      }
    }
    if (const auto* error = picker.error()) {
      m.addLabel(values.x + kit::kSpace, values.top, kValues - 2 * kit::kSpace, kStep,
                 movieTvErrorText(*error), kit::kRowSize, false, 3).popup = true;
      auto& retry = item(values.x, kTop + 2 * kStep, kChoice, m.text().network.tryAgain, press(*current));
      retry.part = PartKind::Dialog;
      retry.raised = true;
      return;
    }
    if (options.empty()) {
      m.addLabel(values.x + kit::kSpace, values.top, kValues - 2 * kit::kSpace, kStep,
                 picker.loading() ? t.loading : t.noResults, kit::kRowSize, true).popup = true;
      return;
    }
    const auto& ids = selected(grid.list, *current);
    for (int i = 2 * values.first(); i < std::min(int(options.size()), 2 * values.end()); ++i) {
      const auto& option = options[i];
      const double x = values.x + (i % 2) * (kChoice + kit::kSpacePiece);
      const double y = values.top + (i / 2 - values.first()) * kStep;
      auto& b = item(x, y, kChoice, name(t, option), press(*current, option.id));
      b.selected = std::find(ids.begin(), ids.end(), option.id) != ids.end();
      if (m.textWidth(b.label, b.fontSize, false) > kChoice - 2 * kit::kSpace - (b.selected ? 24 : 0))
        b.tooltip = b.label;
    }
  }

  void move(Column& column, double position) {
    const int before = column.first();
    column.row = std::clamp(position, 0.0, column.limit());
    if (column.first() == before) return;
    m.hideTooltipWhileScrolling();
    m.browserChanged(kTop - kPad, kTop + height + kPad, column.x - kPad, column.right() + kPad);
  }

  void bar(const Column& column) {
    if (!column.limit()) return;
    // The page's own Scrollbar always moves its poster grid. Give each
    // column a separate target, with the same thumb size and hit width.
    const double x = column.x + column.width;
    auto& hit = item(x, column.top, kScrollbarW, {}, [&m = m, left = kinds.x, choices = &column == &values] {
      auto drag = [&m, left, choices] {
        if (!m.openList_.is(Dropdown::Filters)) return;
        auto* grid = std::get_if<MovieTvStack::Grid>(&state(m).stack.top().screen);
        if (!grid) return;
        FilterLayout layout(m, *grid, left);
        auto& bar = choices ? layout.values : layout.kinds;
        if (bar.limit()) layout.move(bar, bar.at(m.pointerY_));
      };
      m.beginPress(PopupScrollPress{drag});
      drag();
      return MenuCommand{};
    });
    hit.h = column.height();
    double trackX, w;
    scrollbarTrack(hit, trackX, w);
    auto& track = item(trackX, column.top, w, {}, {});
    track.well = true;
    track.h = column.height();
    const double y = column.top + (column.height() - column.thumb()) * column.first() / column.limit();
    auto& thumb = item(trackX, y, w, {}, {});
    thumb.h = column.thumb();
    thumb.part = PartKind::List;
    thumb.look = static_cast<int>(ListLook::None);
    thumb.primary = true;
  }

  void popup() {
    // Keep the box stable even while the server is looking up choices.
    const double width = (current ? values.x + kValues + kScrollbarW : kinds.right()) - kinds.x;
    const double over = std::max(0.0, kinds.x + width + kPad - kContentRight);
    kinds.x -= over;
    values.x -= over;
    m.addLabel(kinds.x, kTop, width, height, {}, kit::kRowSize).popup = true;
    for (int i = kinds.first(); i < kinds.end(); ++i)
      kind(grid.list.filters()[i], kTop + (i - kinds.first()) * kStep);
    bar(kinds);
    if (!grid.list.query().filters.empty()) {
      const double w = std::clamp(m.textWidth(t.clearFilters, kit::kWellSize, false) + 2 * kit::kSpace,
                                  190.0, kKinds);
      auto& clear = item(kinds.x, kTop + height - kBrowserToolsH, w, t.clearFilters, [&m = m] {
        auto& grid = std::get<MovieTvStack::Grid>(state(m).stack.top().screen);
        grid.filters.clear(grid.list);
        restart(m, grid);
        return MenuCommand{};
      });
      clear.h = kBrowserToolsH;
      clear.fontSize = kit::kWellSize;
      clear.part = PartKind::Dialog;
      clear.raised = true;
    }
    if (current) {
      auto& divider = item(kinds.right() + kit::kSpaceTight, kTop, kNavRuleH, {}, {});
      divider.well = true;
      divider.h = height;
      choices();
      bar(values);
    }
    if (typing) {
      // Keep the keyboard inside the dropdown's hit area. While holding a
      // letter, release must choose only an accent, not another normal key.
      const auto first = m.buttons_.size();
      constexpr double gap = kit::kSpaceTight;
      m.layoutKeyboard(kBrowser, kinds.x + width / 2, -1, (width + gap) / 13 - gap);
      for (size_t i = first; i < m.buttons_.size(); ++i) {
        auto& b = m.buttons_[i];
        if (m.keyboard_.popup && b.keyCap) b.key = false;
        if (b.keyCap) b.raised = true;
        b.popup = true;
      }
    }
  }
};

void Menu::Impl::MovieTvPages::layoutFilters(Impl& m, MovieTvStack::Grid& grid, double x) {
  const auto& list = grid.list;
  if (list.filters().empty()) return grid.filters.close();
  const auto& t = m.text().movieTv;
  const bool open = m.openList_.is(Dropdown::Filters);
  const size_t count = list.query().filters.size();
  std::string label = t.filters;
  if (count) label += " · " + std::to_string(count);
  auto button = StashPages::actionButton(m, label, StashIcon::Filters, [&m] {
    m.openList_.toggle(Dropdown::Filters);
    return MenuCommand{};
  }, x, kBrowserToolsY, kBrowserToolsH);
  button.opens = Dropdown::Filters;
  button.latched = open || count;
  for (const auto& filter : list.filters()) {
    const auto text = summary(t, grid, filter);
    if (text.empty()) continue;
    if (!button.tooltip.empty()) button.tooltip += ", ";
    button.tooltip += text;
  }
  if (button.tooltip.empty()) button.tooltip = m.text().stash.tipFilters;
  m.buttons_.push_back(std::move(button));
  if (!open) {
    if (m.editing_) stopEditing(m);
    return grid.filters.close();
  }
  grid.filters.open(list);
  FilterLayout(m, grid, x + FilterLayout::kPad).popup();
}

bool Menu::Impl::MovieTvPages::scrollFilters(Impl& m, double rows) {
  if (!m.openList_.is(Dropdown::Filters)) return false;
  m.list_.stickAt = 0;  // the poster grid's letter hasn't moved
  auto* grid = std::get_if<MovieTvStack::Grid>(&state(m).stack.top().screen);
  double box[4];
  if (!grid || m.pointerPanel_ != kBrowser || !m.popupBox(kBrowser, box)) return true;
  FilterLayout layout(m, *grid, box[0] + FilterLayout::kPad);
  auto& column = m.pointerX_ < layout.values.x ? layout.kinds : layout.values;
  layout.move(column, column.row + rows);
  return true;
}
