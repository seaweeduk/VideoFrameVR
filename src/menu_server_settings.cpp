// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_server_settings.h"

#include "menu_movietv.h"
#include "menu_stash.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kHead = 84, kSaved = 126, kLink = 108;

const StashSettings* sceneServer(const MenuView& view, ServerKind kind) {
  return savedServer(*view.stash, *view.otherServers, kind);
}

}  // namespace

void Menu::Impl::leaveMediaServers() {
  settingsPages_.servers = {};
  settingsPages_.movieTv = {};
  cursor_ = {};
  editing_ = false;
  if (!std::holds_alternative<MovieTvView::Idle>(view_.movieTv->setup))
    queueCommand({MenuCommand::CancelMovieTv});
}

void Menu::Impl::layoutMediaServers(PageLayout& page) {
  auto& state = settingsPages_.servers;
  state.rules.clear();
  state.headings.clear();
  state.rows.clear();
  const auto& movies = *view_.movieTv;
  const auto shown = StashPages::settingsShown(*this);

  // Rebuild positions from the current view. Only the identity survives a reorder.
  std::vector<ServerSettings::Saved> rows;
  rows.reserve(movies.servers.size() + 2);
  std::optional<size_t> selected;
  size_t connected = 0;
  const auto* managed = state.managed();
  auto append = [&](const auto* server, const auto& id, bool online) {
    if (managed && managed->matches(id)) selected = rows.size();
    rows.emplace_back(server);
    if (online) ++connected;
  };
  auto scene = [&](ServerKind kind) {
    if (const auto* saved = sceneServer(view_, kind))
      append(saved, kind, saved->enabled && shown.lamp == Lamp::Ok);
  };
  scene(ServerKind::Stash);
  for (const auto& server : movies.servers)
    append(&server, server.id, std::holds_alternative<MovieTvView::Connected>(server.connection));
  scene(ServerKind::Xbvr);

  if (managed && !selected) {
    openList_.close();
    state.showList(state.page);
  }
  if (rows.empty()) {
    state.showList(0);
  } else if (selected) {
    state.page = *selected / MediaServersPage::kPerPage;
  } else {
    state.page = std::min(state.page, (rows.size() - 1) / MediaServersPage::kPerPage);
  }
  const bool adding = rows.empty() || std::holds_alternative<MediaServersPage::Add>(state.panel);
  auto group = adding ? ServerSettings::picker(*this, page, rows.empty())
                      : ServerSettings::list(*this, page, rows, connected, selected, shown);
  const auto* error = std::get_if<MovieTvError>(&movies.setup);
  if (movies.saveFailed || (error && error->reason == MovieTvError::Reason::SaveFailed)) {
    const auto& t = text().movieTv;
    group.status(Lamp::Failed, t.saveFailed, {{t.retrySave, "", command(MenuCommand::RetryMovieTvSave)}});
  }
  if (!selected) return;
  const auto& current = rows[*selected];
  if (const auto* saved = std::get_if<const StashSettings*>(&current))
    StashPages::manageServer(*this, page, **saved, shown);
  else
    MovieTvPages::manageServer(*this, page, *std::get<const MovieTvView::Server*>(current));
}

Menu::Impl::Action Menu::Impl::ServerSettings::manage(Impl& m, MediaServersPage::Selection id,
                                                     const std::string& name) {
  return {m.text().movieTv.manage, name, [&m, id = std::move(id)] {
    m.settingsPages_.servers.manage(id);
    m.openList_.close();
    m.pageScroll_ = 0;
    m.dirty_ = true;
    return MenuCommand{};
  }};
}

std::function<MenuCommand()> Menu::Impl::ServerSettings::back(Impl& m, size_t page) {
  return [&m, page] {
    m.settingsPages_.servers.showList(page);
    m.openList_.close();
    m.pageScroll_ = 0;
    m.dirty_ = true;
    return MenuCommand{};
  };
}

Menu::Impl::Button& Menu::Impl::ServerSettings::button(Impl& m, const Action& action, double right,
                                                       double cy, double limit, Icon icon) {
  auto b = m.textButton(action.label, icon, action.action, action.primary);
  b.panel = kBrowser;
  b.fontSize = kit::kRowSize;
  b.h = kButton;
  const double width = m.textWidth(b.label, b.fontSize, false) + 40 + (icon == Icon::None ? 0 : 38);
  b.w = std::min(width, limit);
  b.x = right - b.w;
  b.y = cy - b.h / 2;
  b.radius = kit::kCorner;
  b.disabled = action.disabled;
  b.tooltip = width > limit ? b.label : action.tooltip;
  m.buttons_.push_back(std::move(b));
  return m.buttons_.back();
}

Menu::Impl::GroupLayout Menu::Impl::ServerSettings::panel(Impl& m, PageLayout& page, int column,
                                                         const std::string& title, const Action& action,
                                                         const std::string& note) {
  constexpr double full = 3 * PageLayout::kColumnW + 2 * kit::kSpace;
  const double left = m.settingsPages_.servers.managed() ? std::round(full * .522) : full;
  const double offset = column ? left + 20 : 0;
  const double x = PageLayout::columnX(0) + offset, w = column ? full - offset : left;
  const double y = m.pageTop_ + PageLayout::kTop;
  auto group = page.groupAt(column, x, y, w, "");
  group.room(kHead - kit::kGroupTitle - kit::kSpaceTight);
  double right = x + w - 32;
  if (action.action) {
    auto& b = button(m, action, x + w - kInset, y + kHead / 2, w / 2);
    b.bare = true;
    right = b.x - kit::kSpace;
  } else if (!note.empty()) {
    const double width = std::min(w / 2, m.textWidth(note, 24, false) + 2);
    m.addLabel(right - width, y, width, kHead, note, 24, true);
    right -= width + kit::kSpace;
  }
  m.settingsPages_.servers.headings.push_back({x + 32, y, right - x - 32, title});
  return group;
}

void Menu::Impl::ServerSettings::rule(Impl& m, const GroupLayout::Box& box) {
  m.settingsPages_.servers.rules.push_back({box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace});
}

void Menu::Impl::ServerSettings::row(Impl& m, GroupLayout& group, Icon icon, const std::string& name,
                                     const std::string& detail, ServerLamp lamp, bool selected,
                                     const std::vector<Action>& actions) {
  const auto box = group.room(kSaved - kit::kSpaceTight);
  rule(m, box);
  double right = box.x + box.w - 34;
  for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
    auto& b = button(m, *it, right, box.y + kSaved / 2, (box.w - 380) / actions.size());
    right = b.x - kit::kSpace;
  }
  m.settingsPages_.servers.rows.push_back({box.x, box.y, box.w, right - box.x - 102,
                                          icon, name, detail, lamp, selected});
}

Menu::Impl::GroupLayout Menu::Impl::ServerSettings::picker(Impl& m, PageLayout& page, bool first) {
  Action close;
  if (!first) close = {m.text().back, "", back(m, m.settingsPages_.servers.page)};
  auto group = panel(m, page, 0, m.text().movieTv.addMediaServer, close, {});
  std::vector<Tile> choices;
  MovieTvPages::serverChoices(m, choices);
  for (auto kind : {ServerKind::Stash, ServerKind::Xbvr}) {
    const auto* name = mediaServer(kind).name();
    const auto& t = m.text().stashSetup;
    if (sceneServer(m.view_, kind)) {
      choices.push_back({mediaServerIcon(kind), name, t.manageSaved, "", false, manage(m, kind, name).action});
    } else {
      choices.push_back({mediaServerIcon(kind), name, t.enterAddress, "", false, [&m, kind] {
        StashPages::editServer(m, kStashAddress, kind);
        return MenuCommand{};
      }});
    }
  }
  const auto box = group.room(312 + 2 * kInset);
  const double width = (box.w - 2 * kInset - (choices.size() - 1) * kit::kSpace) / choices.size();
  double x = box.x + kInset;
  for (const auto& item : choices) {
    auto b = m.textButton("", item.icon, item.action);
    b.panel = kBrowser;
    b.caption = item.caption;
    b.detail = item.sub;
    if (m.textWidth(item.sub, 24, false) > width - 12) b.tooltip = item.sub;
    b.x = x;
    b.y = box.y + kInset;
    b.w = width;
    b.h = box.h - 2 * kInset;
    b.radius = kit::kCorner;
    m.buttons_.push_back(std::move(b));
    x += width + kit::kSpace;
  }
  return group;
}

Menu::Impl::GroupLayout Menu::Impl::ServerSettings::list(Impl& m, PageLayout& page, const std::vector<Saved>& rows,
                                                        size_t connected, std::optional<size_t> selected,
                                                        const StashSettingsShown& shown) {
  const auto& t = m.text().movieTv;
  const auto note = MovieTvSettings::named(t.connectedCount, std::to_string(connected));
  auto group = panel(m, page, 0, t.savedServers, {}, note);
  const size_t index = m.settingsPages_.servers.page;
  const size_t first = index * MediaServersPage::kPerPage;
  const size_t end = std::min(rows.size(), first + MediaServersPage::kPerPage);
  for (size_t i = first; i < end; ++i) {
    if (const auto* saved = std::get_if<const StashSettings*>(&rows[i]))
      StashPages::savedRow(m, group, **saved, shown, selected == i);
    else
      MovieTvPages::savedRow(m, group, *std::get<const MovieTvView::Server*>(rows[i]), selected == i);
  }
  const auto box = group.room(88);
  rule(m, box);
  auto& add = button(m, {t.addAnother, "", [&m] {
    m.settingsPages_.servers.addServer();
    m.openList_.close();
    m.pageScroll_ = 0;
    m.dirty_ = true;
    return MenuCommand{};
  }}, 0, box.y + 46, box.w - 32, Icon::Plus);
  add.x = box.x + kit::kSpace;
  add.part = PartKind::Dialog;
  add.bare = add.on = true;
  if (rows.size() > MediaServersPage::kPerPage)
    group.buttons({{m.text().back, "", back(m, index ? index - 1 : 0), !first},
                   {t.moreServers, "", back(m, index + 1), end == rows.size()}});
  return group;
}

Menu::Impl::GroupLayout Menu::Impl::ServerSettings::details(Impl& m, PageLayout& page,
                                                           const std::string& title, const Action& action) {
  return panel(m, page, 1, title, action, {});
}

// Notes can extend a setting's row before the next divider.
void Menu::Impl::ServerSettings::beginRow(Impl& m, GroupLayout& group) {
  rule(m, group.room(19));
}

void Menu::Impl::ServerSettings::toggle(Impl& m, GroupLayout& group, const std::string& label, bool on,
                                        std::function<MenuCommand()> change) {
  rule(m, group.room(8));
  auto& b = group.toggle(label, on, std::move(change)).control();
  b.x += kit::kSpaceTight;
  b.w -= kit::kSpaceWide;
  group.room(0);
}

void Menu::Impl::ServerSettings::linkRow(Impl& m, GroupLayout& group, Icon icon, const std::string& label,
                                        const std::string& detail, const Action& action) {
  const auto box = group.room(kLink - kit::kSpaceTight);
  rule(m, box);
  auto& b = button(m, action, box.x + box.w - kInset, box.y + kLink / 2, box.w / 2);
  const double width = b.x - kit::kSpace - box.x - 82;
  if (m.textWidth(detail, 24, false) > width && b.tooltip != detail)
    b.tooltip = b.tooltip.empty() ? detail : detail + "\n" + b.tooltip;
  m.settingsPages_.servers.rows.push_back({box.x, box.y, box.w, width, icon, label, detail,
                                          ServerLamp::None, false});
}

void Menu::Impl::ServerSettings::actions(Impl& m, GroupLayout& group, const std::vector<Action>& buttons) {
  rule(m, group.room(12));
  const auto first = m.buttons_.size();
  group.buttons(buttons);
  for (size_t i = first; i < m.buttons_.size(); ++i) {
    auto& b = m.buttons_[i];
    b.x += kit::kSpaceTight;
    b.part = PartKind::Dialog;
    b.on = true;
    b.h = kButton;
    b.y -= 2;
  }
  group.room(6);
}

void Menu::Impl::ServerSettings::footer(Impl& m, GroupLayout& group, const MediaServersPage::Selection& id) {
  const auto box = group.room(92);
  rule(m, box);
  auto& forget = button(m, {m.text().movieTv.forget, "", [&m, id] {
    if (const auto* kind = std::get_if<ServerKind>(&id))
      StashPages::forgetServer(m, *kind);
    else
      m.settingsPages_.servers.askForget(id);
    m.dirty_ = true;
    return MenuCommand{};
  }}, 0, box.y + 48, box.w / 2);
  forget.x = box.x + kInset;
  forget.part = PartKind::Dialog;
  forget.bare = forget.dangerHover = true;
  button(m, {m.text().done, "", back(m, m.settingsPages_.servers.page), false, true},
         box.x + box.w - kInset, box.y + 48, box.w / 2 - 2 * kInset);
}

void Menu::Impl::drawServerSettings(cairo_t* cr) const {
  const auto& shown = settingsPages_.servers;
  const auto& pal = palette();
  cairo_save(cr);
  cairo_rectangle(cr, 0, list_.top, kBrowserWidth, list_.bottom - list_.top);
  cairo_clip(cr);
  cairo_translate(cr, 0, -pageScroll_);
  for (const auto& line : shown.rules) cairo_rectangle(cr, line.x, line.y, line.w, 1.5);
  setColor(cr, pal.rule);
  cairo_fill(cr);
  for (const auto& heading : shown.headings)
    drawText(cr, heading.text, heading.x, heading.y, heading.w, kHead,
             30, true, false, pal.text.r, pal.text.g, pal.text.b);
  for (const auto& row : shown.rows) {
    if (row.lamp == ServerLamp::None) {
      const double cy = row.y + kLink / 2, x = row.x + 82;
      const auto& dim = pal.textDim;
      drawIcon(cr, row.icon, row.x + 42, cy, 28, dim.r, dim.g, dim.b);
      drawText(cr, row.name, x, cy - 38, row.textWidth, 40, kit::kRowSize, false, false,
               pal.text.r, pal.text.g, pal.text.b);
      drawText(cr, row.detail, x, cy + 2, row.textWidth, 38, 24, false, false, dim.r, dim.g, dim.b);
      continue;
    }
    if (row.selected) {
      roundedRect(cr, row.x + 16, row.y + 13, row.w - 32, kSaved - 26, kit::kCorner);
      setColor(cr, pal.accentSoft);
      cairo_fill(cr);
    }
    const double cy = row.y + kSaved / 2, x = row.x + 102;
    drawIcon(cr, row.icon, row.x + 60, cy, 50);
    drawText(cr, row.name, x, cy - 38, row.textWidth, 42, 28, true, false, pal.text.r, pal.text.g, pal.text.b);
    const auto& lamp = row.lamp == ServerLamp::Online ? pal.ok : row.lamp == ServerLamp::Busy ? pal.gold :
                       row.lamp == ServerLamp::Failed ? pal.danger : pal.faint;
    cairo_arc(cr, x + 6, cy + 22, 6.5, 0, 2 * M_PI);
    setColor(cr, lamp);
    cairo_fill(cr);
    const auto ink = row.lamp == ServerLamp::Failed ? pal.textDanger :
                     row.lamp == ServerLamp::Online ? pal.text : pal.textDim;
    drawText(cr, row.detail, x + 24, cy + 3, row.textWidth - 24, 38, 24, false, false, ink.r, ink.g, ink.b);
  }
  cairo_restore(cr);
}
