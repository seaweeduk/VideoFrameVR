// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"
#include "menu_parts.h"
#include "menu_style.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

// One of Relay's sentences with a name in it.
std::string named(const char* sentence, const std::string& name) {
  char text[512];
  std::snprintf(text, sizeof(text), sentence, name.c_str());
  return text;
}

using M = Menu::Impl;
using Devices = RelayMenu::Devices;
using View = Devices::View;
using Link = RelayStatus::Link;
using Local = RelayStatus::Local;
using Tools = RelayStatus::Tools;
using Phase = RelayInstallStatus::Phase;

}  // namespace

class Menu::Impl::RelaySettingsLayout {
  using Group = GroupLayout;
 public:
  explicit RelaySettingsLayout(M& menu)
      : m(menu), state(M::RelayPages::state(m)), devices(state.devices),
        s(m.view_.relayStatus), t(m.text().relay) {}
  void layout(M::PageLayout& page);

 private:
  void list(Group& group);
  void pairing(Group& group);
  void sources(Group& group);
  void pager(Group& group, size_t count, size_t& index);
  void row(Group& group, Icon icon, const std::string& name, const std::string& note,
           Lamp lamp, const std::vector<Action>& actions);
  Action view(const char* label, View next, std::string pc = {});
  Action choose(const char* label, const std::string& id);
  static constexpr size_t kPage = 4;
  M& m;
  RelayMenu& state;
  Devices& devices;
  const RelayStatus& s;
  const RelayStrings& t;
};

auto Menu::Impl::RelaySettingsLayout::view(const char* label, View next, std::string pc) -> Action {
  return {label, "", [&m = m, &d = devices, next, pc = std::move(pc)] {
    d.view = next;
    d.pc = pc;
    d.discovered.clear();
    d.found = 0;
    if (next == View::Add) d.discover(m.view_.relayStatus.found);
    m.dirty_ = true;
    if (next == View::Frame && m.view_.relayStatus.install.phase == Phase::Idle &&
        !m.view_.relayStatus.install.active()) return MenuCommand{MenuCommand::CheckRelayRelease};
    return MenuCommand{};
  }};
}

auto Menu::Impl::RelaySettingsLayout::choose(const char* label, const std::string& id) -> Action {
  return {label, "", [&m = m, &d = devices, id] {
    d.view = View::List;
    m.dirty_ = true;
    return MenuCommand{MenuCommand::ChooseRelay, 0, id};
  }};
}

void Menu::Impl::RelaySettingsLayout::row(Group& group, Icon icon, const std::string& name, const std::string& note,
                                          Lamp lamp, const std::vector<Action>& actions) {
  const auto box = group.room(128);
  state.rules.push_back({box.x + 16, box.y - 4, box.w - 32});
  double right = box.x + box.w - 24;
  const double x = box.x + (icon == Icon::None ? kit::kSpace : 96);
  if (icon != Icon::None) state.marks.push_back({icon, box.x + 48, box.y + box.h / 2});
  for (auto a = actions.rbegin(); a != actions.rend(); ++a) {
    const bool add = icon == Icon::Computer && s.saved.empty();
    auto b = m.textButton(a->label, add ? Icon::Plus : Icon::None, a->action, a->primary);
    if (add) b.part = PartKind::Dialog;
    b.disabled = a->disabled;
    b.panel = kBrowser;
    b.fontSize = kit::kRowSize;
    b.h = 56;
    b.w = std::min((box.w - 300) / actions.size() - kit::kSpaceTight,
                   m.textWidth(b.label, b.fontSize, false) + 2 * kButtonPadX + (add ? 38 : 0));
    b.x = right - b.w;
    b.y = box.y + (box.h - b.h) / 2;
    b.radius = kit::kCorner;
    b.tooltip = m.shortened(b.label, b.fontSize, b.w - 2 * kButtonPadX, 1) ? b.label : a->tooltip;
    right = b.x - kit::kSpace;
    m.buttons_.push_back(std::move(b));
  }
  const auto w = right - x - kit::kSpaceTight;
  m.addLabel(x, box.y + (note.empty() ? 43 : 22), w, 42, name, 28);
  if (!note.empty()) {
    const bool busy = lamp == Lamp::Busy;
    const bool idle = lamp == Lamp::None && icon == Icon::Computer && !s.saved.empty();
    if (idle) state.marks.push_back({Icon::None, x + 6, box.y + 84});
    if (busy) state.marks.push_back({Icon::Refresh, x + 14, box.y + 84});
    const auto pad = busy ? 38 : idle ? 24 : 0;
    auto& detail = m.addLabel(x + pad, box.y + 65, w - pad, 38, note, 24, lamp != Lamp::Ok);
    if (!busy) detail.lamp = static_cast<int>(lamp);
  }
}

void Menu::Impl::RelaySettingsLayout::pager(Group& group, size_t count, size_t& index) {
  if (count <= kPage) return;
  auto turn = [&m = m, &index](size_t next) {
    return [&m, &index, next] {
      index = next;
      m.dirty_ = true;
      return MenuCommand{};
    };
  };
  group.buttons({{m.text().back, "", turn(index ? index - 1 : 0), !index},
                 {t.morePcs, "", turn(index + 1), (index + 1) * kPage >= count}});
}

void Menu::Impl::RelaySettingsLayout::list(Group& group) {
  const auto& r = s.install;
  if (s.local != Local::Hidden && r.phase != Phase::Unavailable) {
    const bool starting = s.local == Local::Starting || (s.onDevice && s.link == Link::Connecting);
    const bool working = starting || (s.onDevice && (s.tools == Tools::Checking || s.tools == Tools::Installing));
    const bool failed = s.local == Local::Failed || (s.onDevice && s.tools == Tools::Failed);
    const bool stopping = s.local == Local::Stopping || r.phase == Phase::Removing;
    const auto note = r.phase == Phase::RemovalFailed ? t.removeFailed : stopping ? m.text().loading :
                      starting ? t.starting : s.local == Local::Failed ? t.localFailed :
                      s.onDevice && s.tools != Tools::Ready ? (s.progress.empty() ? t.tools : s.progress) :
                      s.onDevice ? t.inUse : !r.active() ? t.standalone : t.ready;
    std::vector<Action> actions;
    if (!stopping && r.phase != Phase::RemovalFailed) {
      if (!r.active() && !r.bundled) actions.push_back(view(t.setup, View::Frame));
      else if (!s.onDevice) actions.push_back({failed ? m.text().network.tryAgain : !r.active() ? t.setup : t.useLocal,
                                              "", command(MenuCommand::ChooseLocalRelay)});
      else if (failed) actions.push_back({m.text().network.tryAgain, "", command(MenuCommand::RetryRelayTools)});
    }
    if (r.active() || r.phase == Phase::RemovalFailed) actions.push_back(view(t.manage, View::Frame));
    row(group, Icon::Headset, t.local, note, failed || r.phase == Phase::RemovalFailed ? Lamp::Failed :
        working || stopping ? Lamp::Busy : s.onDevice ? Lamp::Ok : Lamp::None, actions);
    if ((working || failed) && !s.progress.empty() && m.shortened(s.progress, 23, 380, 1))
      group.note(s.progress, true);
    if (r.active() && !r.bundled)
      group.toggle(t.autoUpdate, m.view_.relayAutoUpdate, command(MenuCommand::ToggleRelayUpdates));
  }
  const auto& pcs = s.saved;
  devices.saved = std::min(devices.saved, pcs.empty() ? 0 : (pcs.size() - 1) / kPage);
  for (size_t i = kPage * devices.saved; i < std::min(pcs.size(), kPage * (devices.saved + 1)); ++i) {
    const auto& p = pcs[i];
    const bool selected = s.selected == p.id;
    const bool active = selected && s.link == Link::Connected;
    std::vector<Action> actions;
    if (!selected && p.online) actions.push_back(choose(p.pairAgain ? t.tryAgain : m.text().network.connect, p.id));
    actions.push_back(view(t.manage, View::Computer, p.id));
    std::string note = active ? t.inUse : p.online ? t.online : t.offline;
    if (p.pending) note = named(t.pending, note);
    if (p.id == s.preferred) note = named(t.preferred, note);
    row(group, Icon::Computer, p.name,
        note, active ? Lamp::Ok : Lamp::None, actions);
  }
  pager(group, pcs.size(), devices.saved);
  if (pcs.empty()) row(group, Icon::Computer, t.pc, t.pcHint, Lamp::None, {view(t.addPc, View::Add)});
  else {
    const auto box = group.room(88);
    state.rules.push_back({box.x + 16, box.y - 4, box.w - 32});
    auto b = m.textButton(t.addPc, Icon::Plus, view(t.addPc, View::Add).action);
    b.panel = kBrowser;
    b.part = PartKind::Dialog;
    b.bare = b.on = true;
    b.x = box.x + 16;
    b.y = box.y + 12;
    b.h = 64;
    b.radius = kit::kCorner;
    b.fontSize = kit::kRowSize;
    b.w = 76 + m.textWidth(b.label, b.fontSize, false);
    m.buttons_.push_back(std::move(b));
  }
}

void Menu::Impl::RelaySettingsLayout::pairing(Group& group) {
  const auto name = s.name.empty() ? t.pc : s.name;
  const Action cancel{m.text().cancel, "", command(MenuCommand::ChooseRelay)};
  const Action retry{m.text().network.tryAgain, "", command(MenuCommand::PairRelayAgain)};
  if (s.link == Link::ShowingCode) {
    group.status(Lamp::Busy, named(t.pairing, name));
  } else if (s.link == Link::Refused) {
    group.status(Lamp::Failed, s.refusal ? (s.refusal->empty() ? named(t.refused, name) : *s.refusal) : t.timedOut,
                 {retry, cancel});
  } else if (s.link == Link::Connecting) {
    group.status(Lamp::Busy, named(t.connecting, name), {cancel});
  } else if (s.link == Link::WaitingToRetry) {
    group.status(Lamp::Busy, named(t.lost, name), {retry, cancel});
  } else if (s.link == Link::Looking && !s.selected.empty()) {
    group.status(s.notFound ? Lamp::Failed : Lamp::Busy, named(s.notFound ? t.notFound : t.looking, name),
                 {retry, cancel});
  } else {
    group.note(t.chooseDevice, true);
  }
}

void Menu::Impl::RelaySettingsLayout::sources(Group& group) {
  if (!s.onDevice && s.link != Link::Connected) return pairing(group);
  if (!s.onDevice) {
    row(group, Icon::Computer, s.name, t.onPc, Lamp::None, {});
  } else {
    const auto& summary = state.summary;
    if (!summary || summary->state == relay::SourcesPage::State::Waiting) {
      row(group, Icon::Headset, t.local, m.text().loading, Lamp::Busy, {});
      return;
    }
    size_t shown = 0;
    for (size_t i = 0; i < summary->actions.size() && shown < 3; ++i) {
      const auto& a = summary->actions[i];
      if (a.source.empty() || a.input != relay::SourcesPage::Action::Input::None) continue;
      ++shown;
      row(group, RelayPages::serviceIcon(a.source), a.label, a.note, a.role == "signout" ? Lamp::Ok : Lamp::None,
          {{a.button.empty() ? t.manage : a.button, a.label, [page = summary, i] {
        MenuCommand c{MenuCommand::SubmitRelaySource, 0, {}, static_cast<int>(i)};
        c.sourcePage = page;
        return c;
      }}});
    }
    if (shown != summary->actions.size() || !shown)
      group.button(t.sources, command(MenuCommand::OpenRelaySources));
  }
  if (!s.onDevice || s.tools == Tools::Ready) {
    const auto box = group.room(88);
    state.rules.push_back({box.x + 16, box.y - 4, box.w - 32});
    auto b = m.textButton(t.open, Icon::None, [&m = m] {
      RelayPages::show(m);
      return MenuCommand{};
    }, true);
    b.panel = kBrowser;
    b.fontSize = kit::kRowSize;
    b.w = m.textWidth(b.label, b.fontSize, false) + 48;
    b.x = box.x + box.w - 24 - b.w;
    b.y = box.y + 16;
    b.h = 56;
    b.radius = kit::kCorner;
    m.buttons_.push_back(std::move(b));
  }
}

void Menu::Impl::RelaySettingsLayout::layout(M::PageLayout& page) {
  state.marks.clear();
  state.rules.clear();
  page.pageSwitch(t.enable, m.view_.relay, command(MenuCommand::ToggleRelay), named(t.hint, t.name));
  if (m.settingsPages_.panel == SettingsPanel::SponsorBlock) {
    if (m.view_.relay && !s.confirmStop) return m.layoutSponsorBlock(page);
    m.settingsPages_.panel = SettingsPanel::Sections;
  }
  const double x = M::PageLayout::columnX(0), y = m.pageTop_ + M::PageLayout::kTop + 8;
  constexpr double full = 3 * M::PageLayout::kColumnW + kit::kSpace;
  const double w = std::round(full * .536);
  auto group = page.groupAt(0, x, y, w, t.devices);
  group.room(28);
  m.groups_.back().titleH = 84;
  if (!m.view_.relay) {
    group.note(named(t.hint, t.name));
    return;
  }
  if (s.confirmStop) {
    group.note(t.confirmStop, true);
    group.buttons({{m.text().cancel, "", [] { return MenuCommand{MenuCommand::ToggleRelay, 0, {}, 2}; }},
                   {t.stopVideo, "", [] { return MenuCommand{MenuCommand::ToggleRelay, 0, {}, 1}; }}});
    return;
  }
  if (s.install.phase == Phase::Unavailable) group.note(t.pcOnly, true);
  else if (s.saved.empty() && !s.onDevice) group.note(t.both, true);
  list(group);
  if (s.saveFailed)
    group.status(Lamp::Failed, t.saveFailed, {{m.text().network.tryAgain, "", command(MenuCommand::RetryRelaySave)}});
  auto right = page.groupAt(1, x + w + kit::kSpace, y, full - w, t.sources);
  const auto head = right.room(28);
  m.groups_.back().titleH = 84;
  const std::string name = s.onDevice ? t.local : s.link == Link::Connected ? s.name : "";
  if (!name.empty()) {
    const double label = std::min(head.w / 2, m.textWidth(name, 25, false) + 4);
    m.addLabel(head.x + head.w - label - 24, y, label, 84, name, 25, true);
  }
  sources(right);
  auto playback = page.groupAt(1, x + w + kit::kSpace, page.bottom(1) + kit::kSpace, full - w, m.text().groupPlayback);
  m.layoutRelayPlayback(playback);
}

void RelayMenu::Devices::discover(const std::vector<RelayStatus::Found>& pcs) {
  for (auto& pc : discovered) pc.online = false;
  for (const auto& pc : pcs) {
    auto it = std::find_if(discovered.begin(), discovered.end(), [&](const auto& old) { return pc.id == old.id; });
    if (it != discovered.end()) {
      *it = pc;
      it->online = true;
    } else if (discovered.size() < 64) {
      discovered.push_back(pc);
      discovered.back().online = true;
    }
  }
}

void Menu::Impl::layoutRelaySettings(PageLayout& page) { RelaySettingsLayout(*this).layout(page); }

void Menu::Impl::RelayPages::drawMarks(const Impl& m, cairo_t* cr) {
  if (!m.relay_) return;
  cairo_save(cr);
  cairo_rectangle(cr, 0, m.list_.top, kBrowserWidth, m.list_.bottom - m.list_.top);
  cairo_clip(cr);
  cairo_translate(cr, 0, -m.pageScroll_);
  for (const auto& line : m.relay_->rules) cairo_rectangle(cr, line.x, line.y, line.width, 1.5);
  cairo_set_source_rgba(cr, 1, 1, 1, .07);
  cairo_fill(cr);
  for (const auto& mark : m.relay_->marks) {
    const bool busy = mark.icon == Icon::Refresh;
    const auto& ink = busy ? m.palette().textAccent : m.palette().textDim;
    cairo_save(cr);
    cairo_translate(cr, mark.x, mark.y);
    if (mark.icon == Icon::None) {
      cairo_arc(cr, 0, 0, 6, 0, 2 * M_PI);
      setColor(cr, m.palette().faint);
      cairo_fill(cr);
    }
    if (busy) {
      cairo_rotate(cr, (m.relay_->tick % 20) * M_PI / 10);
      cairo_scale(cr, -1, 1);  // Point the refresh arrows clockwise too.
    }
    m.drawIcon(cr, mark.icon, 0, 0, busy ? 32 : 40, ink.r, ink.g, ink.b);
    cairo_restore(cr);
  }
  cairo_restore(cr);
}
