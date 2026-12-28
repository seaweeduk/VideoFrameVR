// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"

#include "menu_parts.h"
#include "menu_style.h"
#include "platform.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace {
using Link = RelayStatus::Link;
using Sync = RelayStatus::Sync;
using Phase = RelayInstallStatus::Phase;
using View = RelayMenu::Devices::View;
using Sources = relay::SourcesPage;
using Click = std::function<MenuCommand()>;

std::string named(const char* pattern, const std::string& value) {
  char line[512];
  std::snprintf(line, sizeof line, pattern, value.c_str());
  return line;
}

int timeLeft(const RelayStatus& status, const relay::SourcesView& page) {
  using namespace std::chrono;
  if (page && page->prompt) {
    const auto now = static_cast<uint64_t>(std::time(nullptr));
    return page->prompt->until > now ? static_cast<int>(page->prompt->until - now) : 0;
  }
  if (status.link != Link::ShowingCode) return 0;
  return std::max(0, static_cast<int>(ceil<seconds>(status.codeUntil - steady_clock::now()).count()));
}
}  // namespace

// Service IDs select artwork only. Actions belong to the current visit.
auto Menu::Impl::RelayPages::serviceIcon(const std::string& id) -> Icon {
  if (id == "youtube") return Icon::YouTube;
  if (id == "twitch") return Icon::Twitch;
  return Icon::Video;
}

void Menu::Impl::RelayPages::syncDialog(Impl& m) {
  auto& st = *m.relay_;
  const auto& s = m.view_.relayStatus;
  if (st.pairingUntil != s.codeUntil || s.code != RelayStatus::Code::Entry) {
    st.digits.clear();
    st.pairingUntil = s.codeUntil;
  }
  const auto& page = m.view_.relaySources;
  if (st.presented != page) {
    st.presented = page;
    m.dropListPress();
    m.dirty_ = true;
  }
  if (!page || !s.onDevice) st.summary = s.summary;
  const bool settings = m.relaySettingsShown();
  if (m.setupShown()) {
    // Setup opens the modal explicitly, even with the saved switch off.
    // Only a connection requested here can complete that visit.
    if (!settings) return;
    if (st.devices.view == View::Pairing && s.selected == st.devices.pc && s.link == Link::Connected) {
      if (!m.view_.relay) m.queueCommand({MenuCommand::ToggleRelay});
      st.devices = {};
      m.closeDialog();
      return;
    }
  } else {
    const bool visible = m.view_.relay && (settings || m.page_ == Page::Relay);
    const bool wanted = visible && !st.input &&
        (page || (settings && st.devices.view != View::List) || s.link == Link::ShowingCode);
    if (!wanted) {
      if (m.dialog_ == Dialog::Relay) m.closeDialog();
      return;
    }
    if (m.dialog_ == Dialog::None) m.openDialog(Dialog::Relay, "");
    if (m.dialog_ != Dialog::Relay) return;
  }
  const int remaining = timeLeft(s, page);
  if (remaining != st.panel.remaining) {
    const auto& d = m.dialogShown_;
    if (!remaining || !st.panel.remaining) m.dirty_ = true;
    else m.browserChanged(d.y + st.panel.codeY + 120, d.y + st.panel.codeY + 192, d.x, d.x + d.w);
    st.panel.remaining = remaining;
  }
  st.promptShown = page && page->prompt && remaining;
}

// Native popup buttons share the menu's focus, press and modal hit testing.
// Measure in panel coordinates, then centre the finished panel as one unit.
class Menu::Impl::RelayDialog {
 public:
  explicit RelayDialog(Impl& menu)
      : m(menu), st(*m.relay_), panel(st.panel), d(m.dialogShown_), t(m.text().relay), pal(m.palette()) {}
  void layout();

 private:
  static constexpr double pad = 34, width = 800, inner = width - 2 * pad;
  Impl& m;
  RelayMenu& st;
  RelayMenu::Panel& panel;
  DialogShown& d;
  const RelayStrings& t;
  const Palette pal;
  double y = 24;

  void title(const std::string& label, Icon icon, Click close);
  void label(const std::string& text, double x, double w, double h, int size, bool bold,
             Rgba ink, Icon icon = Icon::None, int lines = 1);
  void paragraph(const std::string& text, int maxLines = 4);
  void rule();
  Button& button(const std::string& text, Click click, Icon icon = Icon::None, double x = 0);
  void code(const std::string& address, const std::string& value, Click cancel);
  void pairing();
  void setupDevices();
  void back(Click click);
  void device(Icon icon, const std::string& name, const std::string& note, Click click, bool disabled = false);
  Click pair(const std::string& id);
  Click accept(MenuCommand command);
  void discover();
  Click go(View view, MenuCommand command = {});
  void confirm(bool forget);
  void computer();
  void sharing();
  void frame();
  void service(Icon icon, const std::string& name, const std::string& note, const char* action, Click click);
  void services(const relay::SourcesView& page);
  void sources(const relay::SourcesView& page);
  void actions(const relay::SourcesView& page, bool subscriptions);
};

void Menu::Impl::RelayDialog::label(const std::string& text, double x, double w, double h, int size,
                                   bool bold, Rgba ink, Icon icon, int lines) {
  d.texts.push_back({text, x, y, w, h, size, bold, {ink.r, ink.g, ink.b, 1}, lines, false, icon});
}

void Menu::Impl::RelayDialog::paragraph(const std::string& text, int maxLines) {
  if (text.empty()) return;
  if (const auto end = text.find('\n'); end != std::string::npos) {
    paragraph(text.substr(0, end), maxLines);
    paragraph(text.substr(end + 1), maxLines);
    return;
  }
  const int n = std::max(1, m.wrappedLines(text, inner, kit::kRowSize, maxLines));
  label(text, pad, inner, 36 * n, kit::kRowSize, false, pal.textDim, Icon::None, n);
  y += 36 * n + 16;
}

void Menu::Impl::RelayDialog::rule() { panel.rules.push_back({pad, y, inner}); }

auto Menu::Impl::RelayDialog::button(const std::string& text, Click click, Icon icon, double x) -> Button& {
  auto b = m.textButton(text, icon, std::move(click));
  b.panel = kBrowser;
  b.popup = b.raised = true;
  b.part = PartKind::Dialog;
  b.fontSize = kit::kRowSize;
  b.radius = kit::kCorner;
  b.w = std::min(inner, m.textWidth(text, b.fontSize, false) + 44 + (icon == Icon::None ? 0 : 38));
  b.x = x ? x : width - pad - b.w;
  b.y = y;
  b.h = kit::kDialogButtonH;
  m.buttons_.push_back(std::move(b));
  return m.buttons_.back();
}

void Menu::Impl::RelayDialog::title(const std::string& text, Icon icon, Click close) {
  label(text, pad, inner - 64, 60, 33, true,
        m.setupShown() && icon != Icon::Warning ? pal.textAccent : pal.text, icon);
  auto& b = button("", std::move(close), Icon::Close, width - pad - 54);
  b.bare = true;
  b.part = PartKind::Plain;
  b.w = b.h = 60;
  b.iconSize = 24;
  b.tooltip = m.text().cancel;
  y += 88;
}

void Menu::Impl::RelayDialog::back(Click click) {
  button(m.text().back, std::move(click), Icon::Arrow, pad).bare = true;
}

void Menu::Impl::RelayDialog::code(const std::string& address, const std::string& value, Click cancel) {
  if (!address.empty()) y += 70;
  panel.codeY = y;
  panel.address = address;
  for (char digit : value) {
    if (!panel.code.empty()) panel.code += value.size() <= 4 ? "\u2002" : "\u2009";
    panel.code += digit;
  }
  y += 202;
  if (m.setupShown()) back(std::move(cancel));
  else button(m.text().cancel, std::move(cancel));
  y += kit::kDialogButtonH;
}

void Menu::Impl::RelayDialog::pairing() {
  const auto& s = m.view_.relayStatus;
  const auto cancel = go(View::List, {MenuCommand::ChooseRelay});
  const auto previous = m.setupShown() ? go(View::Setup, {MenuCommand::ChooseRelay}) : cancel;
  const bool selected = !m.setupShown() || s.selected == st.devices.pc;
  if (!selected || s.link != Link::ShowingCode) {
    title(t.pairPc, Icon::Computer, cancel);
    const auto name = !selected || s.name.empty() ? t.pc : s.name;
    if (selected && s.link == Link::Refused)
      paragraph(s.refusal ? (s.refusal->empty() ? named(t.refused, name) : *s.refusal) : t.timedOut);
    else if (s.link == Link::Looking && s.notFound) paragraph(named(t.notFound, name));
    else paragraph(named(selected && s.link == Link::WaitingToRetry ? t.lost : t.connecting, name));
    back(previous);
    if (!selected || s.link != Link::Connecting) button(m.text().network.tryAgain, pair(st.devices.pc));
    y += kit::kDialogButtonH;
    return;
  }
  title(named(t.pairing, s.name), Icon::Computer, cancel);
  if (!panel.remaining || s.code != RelayStatus::Code::Entry) {
    if (!panel.remaining) paragraph(t.timedOut);
    else if (s.code == RelayStatus::Code::Checking) paragraph(named(t.connecting, s.name));
    else paragraph(named(t.confirm, t.name));
    if (m.setupShown()) back(previous);
    else button(m.text().cancel, cancel);
    y += kit::kDialogButtonH;
    return;
  }
  paragraph(named(t.enterCode, t.name));
  panel.codeY = y;
  for (size_t i = 0; i < 6; ++i) {
    if (i) panel.code += "\u2002";
    panel.code += i < st.digits.size() ? "●" : "○";
  }
  y += 192;
  constexpr double gap = 12, w = (inner - 2 * gap) / 3;
  const auto key = [&](int index, const std::string& label, bool disabled, Click action) -> Button& {
    auto& b = button(label, std::move(action), Icon::None, pad + index % 3 * (w + gap));
    b.y += index / 3 * 80;
    b.w = w;
    b.h = 68;
    b.disabled = disabled;
    return b;
  };
  for (int n = 1; n <= 10; ++n)
    key(n == 10 ? 10 : n - 1, std::to_string(n % 10), st.digits.size() == 6, [&m = m, n] {
      if (m.relay_->digits.size() < 6) m.relay_->digits += static_cast<char>('0' + n % 10);
      m.dirty_ = true;
      return MenuCommand{};
    });
  key(9, m.text().backspace, st.digits.empty(), [&m = m] {
    if (!m.relay_->digits.empty()) m.relay_->digits.pop_back();
    m.dirty_ = true;
    return MenuCommand{};
  });
  key(11, t.pair, st.digits.size() != 6, [&m = m] {
    return MenuCommand{MenuCommand::EnterRelayCode, 0, std::exchange(m.relay_->digits, {})};
  }).primary = true;
  y += 332;
  if (m.setupShown()) back(previous);
  else button(m.text().cancel, cancel);
  y += kit::kDialogButtonH;
}

Click Menu::Impl::RelayDialog::go(View view, MenuCommand command) {
  return [&m = m, view, command = std::move(command)] {
    m.relay_->devices.view = view;
    if (view == View::List) m.closeDialog();
    m.dirty_ = true;
    return command;
  };
}

Click Menu::Impl::RelayDialog::pair(const std::string& id) {
  return [&m = m, id] {
    auto& devices = m.relay_->devices;
    devices.view = View::Pairing;
    devices.pc = id;
    m.dirty_ = true;
    const auto& s = m.view_.relayStatus;
    if (s.selected == id) return MenuCommand{MenuCommand::PairRelayAgain};
    return MenuCommand{MenuCommand::ChooseRelay, 0, id};
  };
}

Click Menu::Impl::RelayDialog::accept(MenuCommand command) {
  return [&m = m, command] {
    m.closeDialog();
    if (m.view_.relay) return command;
    m.queueCommand(command);
    return MenuCommand{MenuCommand::ToggleRelay};
  };
}

void Menu::Impl::RelayDialog::device(Icon icon, const std::string& name, const std::string& note,
                                    Click click, bool disabled) {
  auto& b = button("", std::move(click), Icon::None, pad);
  b.w = inner;
  b.h = 112;
  b.bare = true;
  b.disabled = disabled;
  label("", pad + 16, 54, b.h, 40, false, disabled ? pal.textDim : pal.textAccent, icon);
  label("", width - pad - 36, 36, b.h, 22, false, pal.textDim, Icon::Chevron);
  y += 16;
  label(name, pad + 80, inner - 130, 42, 28, true, disabled ? pal.textDim : pal.text);
  y += 42;
  label(note, pad + 80, inner - 130, 38, 24, false, pal.textDim);
  y += 54;
}

void Menu::Impl::RelayDialog::setupDevices() {
  const auto& s = m.view_.relayStatus;
  if (!kStandaloneHeadset && s.saved.empty()) return discover();
  title(t.section, Icon::Video, go(View::List));
  if (kStandaloneHeadset) {
    const auto& r = s.install;
    const bool checking = r.phase == Phase::Idle && !r.active() && !r.bundled;
    const auto* note = RelayPages::localSetupStatus(m);
    device(Icon::Headset, t.local, note ? note : t.standalone,
           go(View::Frame, checking ? MenuCommand{MenuCommand::CheckRelayRelease} : MenuCommand{}),
           s.local == RelayStatus::Local::Hidden || s.local == RelayStatus::Local::Stopping);
    rule();
  }
  auto& page = st.devices.saved;
  const size_t count = s.saveFailed ? 1 : 3;
  if (!s.saved.empty()) page = std::min(page, (s.saved.size() - 1) / count);
  const auto first = page * count;
  for (size_t i = first; i < std::min(first + count, s.saved.size()); ++i) {
    const auto& pc = s.saved[i];
    const bool current = pc.id == s.selected && s.link == Link::Connected;
    device(Icon::Computer, pc.name, current ? t.inUse : pc.online ? t.online : t.offline, [&m = m, id = pc.id] {
      m.relay_->devices.pc = id;
      m.relay_->devices.view = View::Computer;
      m.dirty_ = true;
      return MenuCommand{};
    });
    rule();
  }
  device(Icon::Computer, t.pairPc, t.pcHint, go(View::Add));
  if (s.saved.size() > count) {
    button(t.morePcs, [&m = m, &page, count] {
      page = (page + 1) * count < m.view_.relayStatus.saved.size() ? page + 1 : 0;
      m.dirty_ = true;
      return MenuCommand{};
    });
    y += kit::kDialogButtonH;
  }
  if (s.saveFailed) {
    paragraph(t.saveFailed);
    button(m.text().network.tryAgain, [] { return MenuCommand{MenuCommand::RetryRelaySave}; });
    y += kit::kDialogButtonH;
  }
}

void Menu::Impl::RelayDialog::discover() {
  auto& devices = st.devices;
  auto close = go(View::List);
  const bool setup = m.setupShown();
  title(setup ? t.pairPc : t.addPc, setup ? Icon::Computer : Icon::None, close);
  paragraph(t.networkHint);
  const size_t count = setup ? 4 : 5;
  const auto& found = devices.discovered;
  const size_t first = devices.found * count;
  for (size_t i = first; i < std::min(first + count, found.size()); ++i) {
    const auto& pc = found[i];
    if (setup) {
      if (i != first) rule();
      device(Icon::Computer, pc.name, pc.online ? t.pairCode : t.offline, pair(pc.id), !pc.online);
      continue;
    }
    rule();
    y += 24;
    auto& b = button(t.pair, [id = pc.id, close] {
      close();
      return MenuCommand{MenuCommand::ChooseRelay, 0, id};
    });
    b.disabled = !pc.online;
    label(pc.name, pad, b.x - pad - 16, 56, 28, true, pal.text, Icon::Computer);
    y += 80;
  }
  if (!setup || found.empty()) {
    rule();
    y += 20;
    panel.busyY = y + 28;
    label(t.listening, pad + 54, inner - 54, 56, 25, false, pal.textDim);
    y += 56;
  }
  if (found.size() > count) {
    button(m.text().back, [&m = m, &devices] {
      --devices.found;
      m.dirty_ = true;
      return MenuCommand{};
    }, Icon::ChevronLeft, pad).disabled = !first;
    button(t.morePcs, [&m = m, &devices] {
      ++devices.found;
      m.dirty_ = true;
      return MenuCommand{};
    }).disabled = first + count >= found.size();
    y += 60;
  }
  if (setup) {
    y += 16;
    back(devices.view == View::Add ? go(View::Setup) : close);
    if (m.view_.relayStatus.found.empty() || m.view_.relayStatus.notFound)
      button(m.text().network.tryAgain, [&m = m] {
        m.relay_->devices.discovered.clear();
        m.relay_->devices.found = 0;
        m.dirty_ = true;
        return MenuCommand{MenuCommand::PairRelayAgain};
      }, Icon::Refresh);
    y += kit::kDialogButtonH;
  }
}

void Menu::Impl::RelayDialog::confirm(bool forget) {
  const auto cancel = go(forget ? View::Computer : View::Frame);
  const auto action = forget ? t.forget : t.remove;
  title(action, Icon::Warning, cancel);
  paragraph(forget ? t.forgetHint : t.removeWhat, 8);
  y += 12;
  button(m.text().cancel, cancel, Icon::None, pad);
  button(action, go(View::List, forget ? MenuCommand{MenuCommand::ForgetRelay, 0, st.devices.pc}
                                      : MenuCommand{MenuCommand::RemoveLocalRelay})).danger = true;
  y += 56;
}

void Menu::Impl::RelayDialog::computer() {
  const auto& s = m.view_.relayStatus;
  const auto close = go(View::List);
  const auto it = std::find_if(s.saved.begin(), s.saved.end(), [&](const auto& p) { return p.id == st.devices.pc; });
  title(it == s.saved.end() ? t.pc : it->name, Icon::None, close);
  if (it != s.saved.end()) {
    if (m.setupShown()) {
      if (s.link == Link::Connected && it->id == s.selected) paragraph(t.onPc);
      else {
        button(it->pairAgain ? t.tryAgain : m.text().network.connect, pair(it->id)).primary = true;
        y += 76;
      }
    } else {
      rule();
      const bool preferred = s.preferred == it->id;
      m.addSwitch(pad, y + 8, inner, 64, t.prefer, preferred, [id = preferred ? "" : it->id] {
        return MenuCommand{MenuCommand::PreferRelay, 0, id};
      }).popup = true;
      y += 80;
      paragraph(t.preferHint);
      rule();
      y += 20;
      if (it->id == s.selected && s.link == Link::Connected) sharing();
      else {
        paragraph(named(t.connectToShare, it->name));
        if (it->id != s.selected) {
          button(m.text().network.connect, go(View::List, {MenuCommand::ChooseRelay, 0, it->id}));
          y += 64;
        }
      }
    }
    y += 20;
    if (m.view_.relay) button(t.forget, go(View::Forget), Icon::None, pad).dangerHover = true;
  }
  button(m.text().done, close);
  y += 56;
}

void Menu::Impl::RelayDialog::sharing() {
  const auto& s = m.view_.relayStatus;
  auto set = [id = s.selected](bool allow) {
    return [id, allow] { return MenuCommand{MenuCommand::SetRelaySharing, allow ? 1.0 : 0.0, id}; };
  };
  switch (s.sync) {
    case Sync::Approval: paragraph(t.approval); break;
    case Sync::Waiting: paragraph(t.waiting); break;
    case Sync::Offer:
      paragraph(t.shareHint, 8);
      button(t.share, set(true));
      y += 64;
      return;
    case Sync::Pending:
    case Sync::Sending: paragraph(t.syncing); break;
    case Sync::Current: paragraph(t.current); break;
    case Sync::Conflict: paragraph(t.conflict); break;
    case Sync::Failed: paragraph(t.syncFailed); break;
    case Sync::Storage: paragraph(t.storage); break;
    case Sync::TooLarge: paragraph(t.tooLarge); break;
  }
  if (!s.sharing) return;
  if (s.sync == Sync::Failed || s.sync == Sync::Storage || s.sync == Sync::TooLarge)
    button(m.text().network.tryAgain, set(true), Icon::None, pad);
  button(t.stopSharing, set(false)).tooltip = t.stopHint;
  y += 64;
}

void Menu::Impl::RelayDialog::frame() {
  const auto& s = m.view_.relayStatus;
  const auto& r = s.install;
  const bool busy = r.phase == Phase::Checking || r.phase == Phase::Downloading || r.phase == Phase::Verifying;
  const bool offer = r.phase == Phase::Offer && !r.active();
  const auto cancel = go(View::List, {MenuCommand::CancelRelayInstall});
  const bool setup = m.setupShown();
  const bool cancelOnClose = offer || r.phase == Phase::Checking || (!setup && busy);
  const auto close = cancelOnClose ? cancel : go(View::List);
  const auto check = [] { return MenuCommand{MenuCommand::CheckRelayRelease}; };
  title(setup ? t.localSetup : t.local, setup ? Icon::Headset : Icon::None, close);
  const bool running = s.local == RelayStatus::Local::Ready || s.local == RelayStatus::Local::Idle;
  if (setup && !s.onDevice && !running && (r.active() || r.phase == Phase::Removed) && !busy && !offer) {
    if (s.local == RelayStatus::Local::Failed) paragraph(t.localFailed);
    else paragraph(t.downloadHint);
    back(go(View::Setup));
    button(t.downloadTools, accept({MenuCommand::ChooseLocalRelay})).primary = true;
    y += kit::kDialogButtonH;
    return;
  }
  const char* failure = nullptr;
  char line[256];
  switch (r.phase) {
    case Phase::Removed: paragraph(t.localHint); break;
    case Phase::Removing: paragraph(m.text().loading); break;
    case Phase::RemovalFailed: paragraph(t.removeFailed); break;
    case Phase::Unavailable: paragraph(t.pcOnly); break;
    case Phase::Current:
    case Phase::Idle:
      if (r.active()) {
        service(Icon::Headset, t.section, r.phase == Phase::Current ? named(t.upToDate, r.installed) : r.installed,
                r.bundled ? nullptr : t.checkLocal, check);
      } else {
        paragraph(t.localHint);
        button(t.getLocal, check);
        y += 68;
      }
      break;
    case Phase::Checking: paragraph(t.checkingLocal); break;
    case Phase::Offer:
      std::snprintf(line, sizeof line, t.available, r.version.c_str(), r.mib);
      if (r.active()) {
        service(Icon::Headset, t.section, line, t.update, [] { return MenuCommand{MenuCommand::InstallRelay}; });
        break;
      }
      paragraph(setup ? t.downloadHint : t.localHint);
      paragraph(line);
      button(t.install, setup ? accept({MenuCommand::InstallRelay}) :
             Click{[] { return MenuCommand{MenuCommand::InstallRelay}; }}).primary = true;
      break;
    case Phase::Downloading:
      std::snprintf(line, sizeof line, t.downloading, r.percent);
      paragraph(line);
      break;
    case Phase::Verifying: paragraph(t.verifying); break;
    case Phase::Staged: paragraph(named(t.staged, r.installed)); break;
    case Phase::Restored: failure = t.restored; break;
    case Phase::NoRelease: failure = t.noRelease; break;
    case Phase::Network: failure = t.checkFailed; break;
    case Phase::Invalid: failure = t.invalidRelease; break;
    case Phase::Storage: failure = t.installStorage; break;
    case Phase::Busy: failure = t.installBusy; break;
  }
  if (busy || offer) {
    button(m.text().cancel, cancel, Icon::None, offer ? pad : 0);
    y += 56;
    return;
  }
  if (failure) {
    paragraph(failure);
    button(m.text().network.tryAgain, check);
    y += 68;
  }
  if (s.onDevice) {
    if (s.tools != RelayStatus::Tools::Ready) paragraph(s.progress.empty() ? t.tools : s.progress);
    if (setup && s.tools == RelayStatus::Tools::Failed) {
      button(m.text().network.tryAgain, accept({MenuCommand::RetryRelayTools}));
      y += 68;
    }
    if (s.sync == Sync::Conflict) paragraph(t.localConflict);
    if (s.sync == Sync::Storage || s.sync == Sync::TooLarge || s.sync == Sync::Failed) {
      paragraph(s.sync == Sync::Storage ? t.storage : s.sync == Sync::TooLarge ? t.tooLarge : t.localPending);
      button(m.text().network.tryAgain, [] { return MenuCommand{MenuCommand::RetryLocalSync}; });
      y += 68;
    }
  }
  y += 20;
  if (r.active() || r.phase == Phase::RemovalFailed || r.phase == Phase::Storage)
    button(t.remove, go(View::Confirm), Icon::None, pad).dangerHover = true;
  if (r.active() && !s.onDevice && s.local != RelayStatus::Local::Stopping)
    button(t.useLocal, go(View::List, {MenuCommand::ChooseLocalRelay}));
  else button(m.text().done, close);
  y += 56;
}

void Menu::Impl::RelayDialog::service(Icon icon, const std::string& name, const std::string& note,
                                     const char* action, Click click) {
  rule();
  y += 28;
  const double right = action ? button(action, std::move(click)).x - 18 : width - pad;
  label("", pad, 60, 56, 40, true, pal.text, icon);
  y -= 12;
  label(name, pad + 68, right - pad - 68, 40, 28, true, pal.text);
  y += 40;
  label(note, pad + 68, right - pad - 68, 40, 24, false, pal.textDim);
  y += 56;
}

void Menu::Impl::RelayDialog::services(const relay::SourcesView& page) {
  title(t.localSources, Icon::None, [] { return MenuCommand{MenuCommand::CloseRelaySources}; });
  for (int i = 0; i < static_cast<int>(page->actions.size()); ++i) {
    const auto& a = page->actions[i];
    service(RelayPages::serviceIcon(a.source), a.label, a.note, a.button.empty() ? t.manage : a.button.c_str(),
            [&m = m, page, i] { return RelayPages::chooseSource(m, page, i); });
  }
  y += 22;
  button(t.settings, [&m = m] { return RelayPages::picker(m); });
  y += 56;
}

void Menu::Impl::RelayDialog::sources(const relay::SourcesView& page) {
  if (!page->actions.empty() && page->actions.size() <= 6 &&
      std::all_of(page->actions.begin(), page->actions.end(), [](const auto& a) { return !a.source.empty(); }))
    return services(page);
  const auto close = [] { return MenuCommand{MenuCommand::CloseRelaySources}; };
  const Icon icon = page->source.empty() ? Icon::None : RelayPages::serviceIcon(page->source);
  title(page->title.empty() ? t.sources : page->title, icon, close);
  if (page->prompt) {
    if (st.promptShown) {
      if (icon != Icon::Twitch) paragraph(page->instructions);
      code(page->prompt->address, page->prompt->code, close);
    } else {
      paragraph(t.expired);
      button(m.text().cancel, close);
      y += 56;
    }
    return;
  }
  if (page->state == Sources::State::Waiting) paragraph(m.text().loading);
  if (page->state == Sources::State::Rejected) paragraph(t.sourceRejected);
  const bool subscriptions = std::any_of(page->actions.begin(), page->actions.end(),
      [](const auto& action) { return action.role == "add" && action.input == Sources::Action::Input::Text; });
  if (!subscriptions) paragraph(page->instructions, 13);
  if (page->operation && (subscriptions || page->operation->message != page->instructions))
    paragraph(page->operation->message, subscriptions ? 2 : 4);
  actions(page, subscriptions);
}

void Menu::Impl::RelayDialog::actions(const relay::SourcesView& page, bool subscriptions) {
  std::vector<int> footer;
  for (int i = 0; i < static_cast<int>(page->actions.size()); ++i) {
    const auto& a = page->actions[i];
    const auto& role = a.role;
    const auto click = [&m = m, page, i] { return RelayPages::chooseSource(m, page, i); };
    if (role == "back" || role == "next" || role == "previous" || role == "cancel") {
      footer.push_back(i);
    } else if (subscriptions && role == "add") {
      rule();
      y += 12;
      const auto& b = button(a.label, click, Icon::Plus);
      label(page->instructions, pad, b.x - pad - 12, 56, 26, true, pal.text);
      y += 68;
    } else if (subscriptions && role == "remove" && !a.subject.empty()) {
      rule();
      auto& b = button(t.removeChannel, click);
      b.bare = b.dangerHover = true;
      b.tooltip = a.label;
      label(a.subject, pad + 6, b.x - pad - 18, 56, 25, false, pal.text);
      y += 58;
    } else {
      const Icon icon = !a.source.empty() ? RelayPages::serviceIcon(a.source) :
                        role == "transfer" ? Icon::Computer : role == "file" ? Icon::Folder :
                        role == "guide" ? Icon::Info : Icon::None;
      auto& b = button(a.note.empty() ? a.label : a.label + " · " + a.note, click, icon, pad);
      b.w = inner;
      if (icon != Icon::None) b.part = PartKind::Tab;
      if (role == "guide") b.bare = b.on = true;
      if (role == "remove" || role == "signout") b.dangerHover = true;
      if (m.shortened(b.label, b.fontSize, inner - 84, 1)) b.tooltip = b.label;
      y += subscriptions ? 68 : 72;
    }
  }
  if (footer.empty()) return;
  y += 10;
  double right = width - pad;
  std::reverse(footer.begin(), footer.end());
  for (int i : footer) {
    const auto& a = page->actions[i];
    auto& b = button(a.label, [&m = m, page, i] { return RelayPages::chooseSource(m, page, i); });
    if (a.role == "back") b.x = pad;
    else {
      b.x = right - b.w;
      right = b.x - 12;
    }
  }
  y += 56;
}

void Menu::Impl::RelayDialog::layout() {
  const auto first = m.buttons_.size();
  const int remaining = panel.remaining;
  panel = {};
  panel.remaining = remaining;
  d = {};
  const bool firstRun = m.setupShown();
  if (firstRun && st.devices.view == View::Setup) setupDevices();
  else if (firstRun && st.devices.view == View::Pairing) pairing();
  else if (!firstRun && m.view_.relaySources) sources(m.view_.relaySources);
  else if (!firstRun && m.view_.relayStatus.link == Link::ShowingCode) pairing();
  else if (st.devices.view == View::Frame) frame();
  else if (st.devices.view == View::Computer) computer();
  else if (st.devices.view == View::Confirm || st.devices.view == View::Forget) confirm(st.devices.view == View::Forget);
  else discover();
  d.w = width;
  d.h = y + pad;
  d.x = (firstRun ? kSetupWidth / 2 : kPageCenterX) - width / 2;
  d.y = std::round(((firstRun ? kSetupHeight : kBrowserHeight) - d.h) / 2);
  for (auto& text : d.texts) {
    text.x += d.x;
    text.y += d.y;
  }
  for (size_t i = first; i < m.buttons_.size(); ++i) {
    m.buttons_[i].x += d.x;
    m.buttons_[i].y += d.y;
  }
}

void Menu::Impl::RelayPages::layoutDialog(Impl& m) { RelayDialog(m).layout(); }

void Menu::Impl::RelayPages::drawDialog(Impl& m, cairo_t* cr) {
  const auto& panel = m.relay_->panel;
  const auto& d = m.dialogShown_;
  const auto& pal = m.palette();
  cairo_save(cr);
  cairo_translate(cr, d.x, d.y);
  for (const auto& r : panel.rules) cairo_rectangle(cr, r.x, r.y, r.width, 1.5);
  cairo_set_source_rgba(cr, 1, 1, 1, .08);
  cairo_fill(cr);
  if (panel.codeY) {
    const auto center = [&](const std::string& text, double y, double h, int size, bool bold, Rgba c) {
      m.drawText(cr, text, 44, y, d.w - 88, h, size, bold, true, c.r, c.g, c.b);
    };
    const double y = panel.codeY;
    if (!panel.address.empty()) center(panel.address, y - 76, 64, 33, true, pal.text);
    m.drawFinish(cr, Finish::Sunk, 34, y, d.w - 68, 120, kit::kCorner);
    center(panel.code, y, 120, 56, true, pal.text);
    char time[32];
    std::snprintf(time, sizeof time, "%d:%02d", panel.remaining / 60, panel.remaining % 60);
    center(named(m.text().relay.expires, time), y + 120, 68, 25, false, pal.textDim);
  }
  if (panel.busyY) {
    cairo_translate(cr, 52, panel.busyY);
    cairo_rotate(cr, (m.relay_->tick % 20) * M_PI / 10);
    cairo_scale(cr, -1, 1);
    const auto& c = pal.textAccent;
    m.drawIcon(cr, Icon::Refresh, 0, 0, 32, c.r, c.g, c.b);
  }
  cairo_restore(cr);
}
