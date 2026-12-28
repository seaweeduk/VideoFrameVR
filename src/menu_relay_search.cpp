// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"

#include "menu_list_parts.h"
#include "menu_style.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

using Kind = relay::Destination::Kind;
using Tail = relay::Tail;

MenuCommand search(uint64_t visit, relay::Search request) {
  MenuCommand c{MenuCommand::BrowseRelay};
  c.browse = std::make_shared<relay::BrowseAction>(
      relay::BrowseAction{relay::BrowseAction::Type::Search, visit, {}, 0, 0, std::move(request)});
  return c;
}

const relay::Choice& selected(const relay::Axis& axis, const std::map<std::string, std::string>& options) {
  const auto it = options.find(axis.id);
  if (it != options.end())
    for (const auto& choice : axis.choices)
      if (choice.id == it->second) return choice;
  return axis.choices.front();
}

// Relay names its choices in English. The two built-in sources' are known by their ids:
// the list they are in (a search option's id, "tab", "order" or "language") and their own.
struct Word {
  std::string_view list, id;
  const char* RelayChoiceStrings::*text;
};
using Words = RelayChoiceStrings;
constexpr Word kWords[] = {
    {"tab", "subs", &Words::subscriptions},
    {"tab", "live", &Words::live},
    {"tab", "channels", &Words::channels},
    {"tab", "following", &Words::following},
    {"tab", "categories", &Words::categories},
    {"tab", "top", &Words::topStreams},
    {"tab", "past", &Words::pastBroadcasts},
    {"tab", "videos", &Words::videos},
    {"format", "", &Words::anyFormat},
    {"format", "vr", &Words::allVr},
    {"sort", "", &Words::relevance},
    {"sort", "popular", &Words::popularity},
    {"period", "", &Words::anyTime},
    {"period", "live", &Words::liveNow},
    {"period", "today", &Words::today},
    {"period", "week", &Words::thisWeek},
    {"period", "month", &Words::thisMonth},
    {"period", "year", &Words::thisYear},
    {"length", "", &Words::anyLength},
    {"length", "short", &Words::under3},
    {"length", "medium", &Words::from3To20},
    {"length", "long", &Words::over20},
    {"order", "popular", &Words::mostViewers},
    {"order", "recent", &Words::recentlyWatched},
    {"order", "following", &Words::following},
    {"order", "", &Words::newest},
    {"order", "views", &Words::mostViewed},
    {"order", "trending", &Words::trending},
    {"language", "", &Words::allLanguages},
    {"language", "other", &Words::otherLanguage},
    {"shorts", "all", &Words::allVideos},
    {"shorts", "hide", &Words::noShorts},
};

// The widest a menu can be for all of them to fit: the short ones keep their width.
double widestMenu(std::vector<double> widths, double room) {
  std::sort(widths.begin(), widths.end());
  for (size_t i = 0; i < widths.size(); ++i) {
    const double share = room / (widths.size() - i);
    if (widths[i] > share) return share;
    room -= widths[i];
  }
  return widths.empty() ? 0 : widths.back();
}

}  // namespace

std::string Menu::Impl::RelayPages::choiceName(const Impl& m, const relay::BrowseView& view, std::string_view list,
                                               const relay::Choice& choice) {
  if (view.source->builtIn())
    for (const auto& word : kWords)
      if (word.list == list && word.id == choice.id) return m.text().relay.choices.*word.text;
  return choice.name;
}

Menu::Impl::Icon Menu::Impl::RelayPages::formatIcon(const std::string& id) {
  if (id == "vr") return Icon::Headset;
  if (id == "360") return Icon::Proj360;
  if (id == "180") return Icon::Proj180;
  if (id == "3d") return Icon::StereoSbs;
  return Icon::Film;
}

std::string Menu::Impl::RelayPages::formatName(const Impl& m, const relay::BrowseView& view, const std::string& id) {
  const auto* scope = relay::searchScope(*view.source, view.search);
  if (!scope) return {};
  for (const auto& axis : scope->options) {
    if (axis.id != "format") continue;
    for (const auto& c : axis.choices)
      if (c.id == id) return choiceName(m, view, axis.id, c);
  }
  return {};
}

// The same pieces lay out and handle the draft and the accepted query.
// Only the latter sends a request as soon as a choice is made.
struct Menu::Impl::RelayPages::Tools {
  Impl& m;
  const relay::BrowseView& v;
  const relay::Search& request;
  double right;
  double x = kContentLeft;

  struct Choices {
    std::vector<ToolPiece> pieces;
    Dropdown opens;
    std::string axis;
    const ToolPiece& current() const {
      const auto it = std::find_if(pieces.begin(), pieces.end(), [](const ToolPiece& p) { return p.chosen; });
      return it == pieces.end() ? pieces.front() : *it;
    }
  };

  double menuWidth(const ToolPiece& p, bool icon) const {
    return m.textWidth(p.label, kit::kWellSize, false) + (icon && p.icon != Icon::None ? 110 : 72);
  }

  void menu(const Choices& choices, double width, bool icon) {
    const auto& [pieces, opens, axis] = choices;
    const auto& current = choices.current();
    Button b = m.textButton(current.label, icon ? current.icon : Icon::None, [&m = m, opens = opens, axis = axis] {
      state(m).openAxis = axis;
      m.openList_.open(opens);
      return MenuCommand{};
    });
    b.panel = kBrowser;
    b.part = PartKind::Select;
    b.opens = opens;
    const bool open = m.openList_.is(opens) && state(m).openAxis == axis;
    b.latched = open || (!axis.empty() && !pieces.front().chosen);
    b.fontSize = kit::kWellSize;
    b.radius = kit::kCorner;
    b.x = x;
    b.y = kBrowserToolsY;
    b.h = kBrowserToolsH;
    b.w = std::min(width, menuWidth(current, icon));
    b.tooltip = b.label;
    m.buttons_.push_back(b);
    if (open) layoutChoices(m, b, pieces);
    x += b.w + kit::kSpaceTight;
  }

  // If the longest choices don't fit, the menus give up their icons, then the tabs become a
  // menu too. Going by the longest keeps the row the same whatever is chosen.
  void row(std::vector<ToolPiece> tabs, const std::vector<Choices>& menus) {
    auto longest = [&](bool icons) {
      double w = 0;
      for (const auto& choices : menus) {
        double most = 0;
        for (const auto& p : choices.pieces) most = std::max(most, menuWidth(p, icons));
        w += most + kit::kSpaceTight;
      }
      return w;
    };
    const double end = right + kit::kSpaceTight;  // the last menu's gap
    const double well = tabs.empty() ? 0 : m.toolsWellWidth(tabs) + kit::kSpace;
    const bool icons = well + longest(true) <= end - x;
    if (!tabs.empty()) {
      if (well + longest(false) <= end - x) {
        if (v.to.kind == Kind::Channel && !m.editingFilter())  // a channel is in none of them
          for (auto& p : tabs) p.chosen = false;
        x = m.toolsWell(x, kBrowserToolsY, tabs) + kit::kSpace;
      } else {
        menu({std::move(tabs), Dropdown::RelaySections, {}}, std::max(180.0, end - x - longest(false)), false);
      }
    }
    std::vector<double> widths;
    for (const auto& choices : menus) widths.push_back(menuWidth(choices.current(), icons));
    const double most = widestMenu(widths, end - x - menus.size() * kit::kSpaceTight);
    for (const auto& choices : menus) menu(choices, most, icons);
  }

  void browse() {
    static const relay::Menus none;
    const auto& offered = v.menus ? *v.menus : none;
    const auto& orders = v.to.kind == Kind::Root && !v.section->orders.empty() ? v.section->orders : offered.orders;
    auto entries = [&](const auto& list, const char* words, const std::string& value, Icon icon, Action action,
                       const std::string& option = {}) {
      std::vector<ToolPiece> pieces;
      for (const auto& item : list) {
        auto& p = pieces.emplace_back();
        p.label = choiceName(m, v, words, item);
        p.icon = icon;
        p.chosen = item.id == value;
        p.action = [visit = v.visit, action, id = item.id, option] { return navigate(action, visit, id, option); };
      }
      return pieces;
    };
    std::vector<Choices> menus;
    if (!orders.empty())
      menus.push_back({entries(orders, "order", v.to.order, Icon::Sort, Action::Order), Dropdown::RelayOrder, {}});
    if (!offered.languages.empty())
      menus.push_back({entries(offered.languages, "language", v.to.language, Icon::Globe, Action::Language),
                       Dropdown::RelayLanguage, {}});
    for (const auto& axis : offered.options) {
      const auto& value = selected(axis, v.chosen);
      const auto icon = axis.id == "shorts" ? Icon::Film : axis.id == "language" ? Icon::Globe : Icon::None;
      menus.push_back({entries(axis.choices, axis.id.c_str(), value.id, icon, Action::Option, axis.id),
                       Dropdown::RelayFilters, axis.id});
    }
    row(entries(v.source->sections, "tab", v.section->id, Icon::None, Action::Section), menus);
  }

  ToolPiece option(const relay::Choice& item, const std::string& axis, bool chosen) const {
    ToolPiece p;
    p.label = choiceName(m, v, axis.empty() ? "tab" : axis, item);
    p.chosen = chosen;
    if (axis == "format") p.icon = formatIcon(item.id);
    if (axis == "sort") p.icon = Icon::Sort;
    if (axis == "period") p.icon = Icon::Clock;
    p.action = [&m = m, visit = v.visit, axis, id = item.id, chosen] {
      auto& st = state(m);
      if (chosen || !st.shown || st.shown->visit != visit) return MenuCommand{};
      auto next = m.editingFilter() ? st.draft : st.shown->search;
      if (axis.empty()) relay::selectScope(*st.shown->source, next, id);
      else next.options[axis] = id;
      if (!m.editingFilter()) return search(visit, std::move(next));
      st.draft = std::move(next);
      return MenuCommand{};
    };
    return p;
  }

  void filters(const relay::Scope& scope) {
    std::vector<ToolPiece> tabs;
    if (v.source->search.size() > 1)
      for (const auto& s : v.source->search) tabs.push_back(option(s, {}, s.id == scope.id));
    std::vector<Choices> menus;
    for (const auto& axis : scope.options) {
      const auto& value = selected(axis, request.options);
      auto& pieces = menus.emplace_back(Choices{{}, Dropdown::RelayFilters, axis.id}).pieces;
      for (const auto& c : axis.choices) pieces.push_back(option(c, axis.id, c.id == value.id));
    }
    row(std::move(tabs), menus);
  }

  std::string hint(const relay::Scope* scope, bool searching) const {
    const auto& t = m.text().relay;
    if (searching && v.source->builtIn()) {
      if (request.scope == "videos") return t.searchVideos;
      if (request.scope == "channels") return t.searchChannels;
      if (request.scope == "live") return t.searchLive;
      if (request.scope == "categories" || (request.scope.empty() && v.section->categories)) return t.searchCategories;
    }
    auto label = named(t.searchSource, v.source->name);
    if (scope && !searching)
      for (const auto& axis : scope->options) {
        const auto& value = selected(axis, request.options);
        if (axis.remembered && value.id != axis.choices.front().id) label += " · " + choiceName(m, v, axis.id, value);
      }
    return label;
  }
};

MenuCommand Menu::Impl::RelayPages::editSearch(Impl& m, bool clear) {
  auto& st = state(m);
  if (!st.shown || !st.shown->source || st.shown->source->search.empty()) return {};
  if (!m.editingFilter()) st.draft = st.shown->search;
  if (clear) st.draft.query.clear();
  m.editing_ = true;
  m.dirty_ = true;
  return {};
}

void Menu::Impl::RelayPages::layoutTools(Impl& m, const relay::BrowseView& v) {
  constexpr double width = 440;
  const double right = m.toolsJumps(kBrowserToolsY, [&m] {
    m.list_.setPosition(0);
    return MenuCommand{};
  }, [&m] {
    m.list_.setPosition(std::max(0, m.list_.count - m.list_.rows));
    return MenuCommand{};
  });
  const bool editing = m.editingFilter();
  const bool searching = editing || v.to.kind == Kind::Search;
  const auto& request = editing ? state(m).draft : v.search;
  if (v.source->search.empty()) return Tools{m, v, request, right}.browse();
  const auto* scope = relay::searchScope(*v.source, request);
  Tools tools{m, v, request, right - width - kit::kSpace};
  m.toolsSearch(right - width, kBrowserToolsY, right, request.query, tools.hint(scope, searching), editing,
                [&m] { return editSearch(m); }, [&m] { return editSearch(m, true); }, {}, Icon::Close);
  if (!searching) tools.browse();
  else if (scope) tools.filters(*scope);
}

void Menu::Impl::RelayPages::layoutEmptySearch(Impl& m, const relay::BrowseView& v) {
  if (m.editingFilter()) return;
  const auto* scope = relay::searchScope(*v.source, v.search);
  if (!scope) return;
  auto wider = v.search;
  for (const auto& axis : scope->options) wider.options[axis.id] = axis.choices.front().id;
  if (wider.options == v.search.options) return;
  const auto box = measure(m, notice(m));
  double right = 0;
  auto& b = m.headerButton(right, m.text().relay.widen, [visit = v.visit, wider] { return search(visit, wider); });
  b.x = m.list_.left + (kListWidth - b.w) / 2;
  b.y = box.buttonY + kBrowserRowH + kit::kSpaceEdge;
}

std::string Menu::Impl::RelayPages::resultCount(const Impl& m, const relay::BrowseView& v) {
  const auto& t = m.text().relay;
  const auto& st = *m.relay_;
  const bool busy = v.tail == Tail::Loading || v.tail == Tail::Slow;
  if (v.grid->cards.empty() || (v.to.kind == Kind::Root && !busy && !st.added)) return {};
  const auto& scope = v.search.scope;
  int kind = 3;
  if (v.to.kind == Kind::Search && v.source->builtIn()) {
    if (scope == "videos") kind = 0;
    if (scope == "channels") kind = 1;
    if (scope == "categories") kind = 2;
  }
  char buf[128];
  std::snprintf(buf, sizeof(buf), t.loaded[kind][st.results != 1], st.results);
  std::string text = buf;
  if (busy) text += std::string(" · ") + t.loadingMore;
  else if (st.added) {
    std::snprintf(buf, sizeof(buf), t.added, st.added);
    text += std::string(" · ") + buf;
  }
  return text;
}

void Menu::Impl::RelayPages::layoutTail(Impl& m, const relay::BrowseView& v, double y) {
  const auto& t = m.text().relay;
  Button line;
  line.panel = kBrowser;
  line.part = PartKind::List;
  line.look = static_cast<int>(ListLook::RelayTail);
  line.scrolls = v.tail != Tail::Partial;
  line.x = m.list_.left + kCardIn;
  line.y = y + 2;
  line.w = kListWidth - 2 * kCardIn;
  line.h = RelayMenu::kTailHeight - 4;
  std::string action;
  switch (v.tail) {
    case Tail::None: return;
    case Tail::Loading:
    case Tail::Slow:
      line.icon = Icon::Refresh;
      line.label = v.tail == Tail::Slow ? t.slow :
                   v.to.kind == Kind::Search && v.source->builtIn() && v.search.scope == "videos"
                       ? t.loadingVideos : t.loadingMore;
      break;
    case Tail::Retry:
    case Tail::Partial: {
      line.icon = Icon::Warning;
      line.label = v.message.empty() ? t.browseFailed : v.message;
      action = t.retry;
      if (v.tail == Tail::Partial) {
        const auto& items = v.grid->pages.back()->items;
        if (!items.empty() && (items.front().format == "360" || items.front().format == "180")) {
          const auto missing = formatName(m, v, items.front().format == "360" ? "180" : "360");
          if (!missing.empty()) action = named(t.retryFormat, missing);
        }
      }
      break;
    }
    case Tail::End: line.label = t.end; break;
    case Tail::More: action = t.more; break;
  }
  const double button = action.empty() ? 0 : std::min(line.w / 3, m.textWidth(action, kit::kRowSize, false) +
                                                                2 * kButtonPadX);
  const double gap = button && !line.label.empty() ? kit::kSpaceEdge : 0;
  const double center = line.x + line.w / 2;
  line.inner = button + gap;
  if (!line.label.empty()) {
    line.wrapW = std::min(line.w - line.inner - 64, m.textWidth(line.label, kit::kRowSize, false) + 4);
    const double cy = y + RelayMenu::kTailHeight / 2;
    if (line.icon == Icon::Refresh && cy - 16 < m.list_.bottom)
      state(m).marks.push_back({line.icon, center - line.wrapW / 2 - kit::kSpaceTight, cy});
    m.buttons_.push_back(line);
  }
  if (!action.empty()) {
    auto b = m.textButton(action, Icon::None, [visit = v.visit, tail = v.tail] {
      return navigate(tail == Tail::More ? Action::More : Action::Retry, visit);
    });
    b.panel = kBrowser;
    b.x = center + (line.wrapW + gap - button) / 2;
    b.y = y + (RelayMenu::kTailHeight - kBrowserRowH) / 2;
    b.w = button;
    b.h = kBrowserRowH;
    b.radius = kit::kCorner;
    b.scrolls = line.scrolls;
    b.fontSize = kit::kRowSize;
    if (line.icon == Icon::Warning) {
      b.part = PartKind::List;
      b.look = static_cast<int>(ListLook::RelayTail);
    }
    m.buttons_.push_back(std::move(b));
  }
}

void Menu::Impl::RelayPages::drawTail(const Impl& m, cairo_t* cr, const Button& b) {
  const auto& pal = m.palette();
  if (b.action) {
    m.drawText(cr, b.label, b.x + kButtonPadX, b.y, b.w - 2 * kButtonPadX, b.h, b.fontSize, false, true,
               pal.gold.r, pal.gold.g, pal.gold.b);
    return;
  }
  const bool busy = b.icon == Icon::Refresh;
  const auto& ink = busy ? pal.textAccent : b.icon == Icon::Warning ? pal.gold : pal.textDim;
  if (b.icon != Icon::None) {
    roundedRect(cr, b.x, b.y, b.w, b.h, kCardCorner);
    if (busy) setColor(cr, pal.accentSoft);
    else setColor(cr, pal.gold, .075);
    cairo_fill(cr);
  }
  const double x = b.x + (b.w - b.inner - b.wrapW) / 2;
  if (busy) {
    const double cy = b.y + b.h / 2, angle = (m.relay_->tick % 20) * M_PI / 10;
    cairo_set_line_width(cr, 4);
    cairo_arc(cr, x - kit::kSpaceTight, cy, 13, 0, 2 * M_PI);
    setColor(cr, pal.text, .18);
    cairo_stroke(cr);
    cairo_arc(cr, x - kit::kSpaceTight, cy, 13, angle, angle + M_PI / 2);
    setColor(cr, ink);
    cairo_stroke(cr);
  }
  m.drawText(cr, b.label, x + (busy ? kit::kSpaceEdge : 0), b.y, b.wrapW, b.h, kit::kRowSize,
             false, true, ink.r, ink.g, ink.b);
}

const std::string& Menu::Impl::RelayPages::typed(const Impl& m) {
  static const std::string none;
  if (m.relay_ && m.relay_->input) return m.relay_->input->text;
  return m.relay_ ? m.relay_->draft.query : none;
}

void Menu::Impl::RelayPages::setText(Impl& m, const std::string& text) {
  auto& st = state(m);
  if (text.size() > (st.input ? st.input->action().maxBytes : 400)) return;
  if (st.input) st.input->text = text;
  else st.draft.query = text;
  m.typedChanged();
}

MenuCommand Menu::Impl::RelayPages::submitText(Impl& m) {
  auto& st = state(m);
  if (st.input) return submitSource(m, st.input->page, st.input->index, st.input->text);
  if (m.view_.relaySources || !st.shown) return {};
  auto request = std::move(st.draft);
  stopEditing(m);
  const auto& current = st.shown->search;
  if (st.shown->to.kind == Kind::Search && st.shown->grid && !st.shown->grid->cards.empty() &&
      request.query == current.query && request.scope == current.scope && request.options == current.options)
    return {};
  return search(st.shown->visit, std::move(request));
}

void Menu::Impl::RelayPages::stopEditing(Impl& m) {
  clearInput(m);
  auto& st = state(m);
  st.draft = {};
  st.restore = true;
  m.openList_.close();
  m.editing_ = false;
  m.dirty_ = true;
}
