// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"

#include "menu_server_settings.h"
#include "menu_stash.h"
#include "menu_sources.h"
#include "stash.h"

// The active library in navigation, its saved setup and the connection editor.

std::string stashAgo(int64_t when) {
  const StashStrings& t = strings().stash;
  const long seconds = static_cast<long>(std::time(nullptr) - when);
  if (seconds < 60) return t.justNow;
  if (seconds < 3600) return stashPrinted(t.minutesAgo, static_cast<int>(seconds / 60));
  if (seconds < 86400) return stashPrinted(t.hoursAgo, static_cast<int>(seconds / 3600));
  const int days = static_cast<int>(seconds / 86400);
  return days == 1 ? std::string(t.oneDayAgo) : stashPrinted(t.daysAgo, days);
}

std::string stashSyncStep(const StashStatus::Syncing& syncing) {
  const StashSetupStrings& t = strings().stashSetup;
  switch (syncing.step) {
    case StashStatus::Syncing::Step::Saving: return t.saving;
    case StashStatus::Syncing::Step::Building: return t.building;
    case StashStatus::Syncing::Step::Fetching: break;
  }
  if (syncing.received == 0) return t.connecting;
  if (syncing.received < 100000) return t.downloadingStart;
  return stashPrinted(t.downloading, stashPrinted("%.1f", syncing.received / 1e6));
}

// Without a catalog: what the sync does, or why there is none.
void StashPages::drawWaiting(const Impl& m, cairo_t* cr, double x, double y, double w) {
  const StashStatus& status = m.stash_->status();
  const Palette& pal = m.palette();
  const StashStatus::Failed* failed = status.failed();
  const StashStatus::Syncing* syncing = status.syncing();
  std::string line = strings().stash.loading;
  if (failed) line = failed->problem == StashProblem::TooOld ? failed->error : strings().stash.noCatalog;
  else if (syncing) line = stashSyncStep(*syncing);
  m.drawText(cr, line, x, y, w, kFileRowH, 27, false, false, pal.textDim.r, pal.textDim.g,
             pal.textDim.b, pal.textDim.a);
  if (!syncing) return;
  const double ink[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a};
  m.drawTextLines(cr, strings().stashSetup.firstSync, x, y + kFileRowH, w, 22, 2, ink, false);
}

std::string stashNumber(long n) {
  std::string digits = std::to_string(n < 0 ? -n : n), out;
  for (size_t i = 0; i < digits.size(); ++i) {
    if (i && (digits.size() - i) % 3 == 0) out += ',';
    out += digits[i];
  }
  return n < 0 ? "-" + out : out;
}

std::string stashPlays(int plays) {
  const StashStrings& t = strings().stash;
  if (plays == 1) return t.onePlay;
  return plays > 1 ? stashPrinted(t.playsCount, stashNumber(plays)) : "";
}

std::string stashScenes(long scenes) {
  const StashStrings& t = strings().stash;
  return scenes == 1 ? std::string(t.oneScene) : stashPrinted(t.count, stashNumber(scenes));
}

std::string stashJoined(const std::vector<std::string>& parts, const char* between) {
  std::string out;
  for (const std::string& p : parts)
    if (!p.empty()) out += (out.empty() ? "" : between) + p;
  return out;
}

Menu::Impl::NavSource StashPages::source(Impl& m) {
  const StashMenu& st = state(m);
  const auto& server = mediaServer(st.kind);
  const StashStrings& t = stringsNamed(server.name()).stash;
  const Page page = m.page_;
  const bool scenes = page == Page::StashScenes;
  const int count = static_cast<int>(st.pins.size());
  const bool hasAllPins = count > 8;
  const bool allPins = hasAllPins && scenes && st.showsFull(StashFull::Pins);
  const int pin = allPins ? -1 : shownPin(m);
  auto open = [&m, kind = st.kind](auto show) {
    return [&m, kind, show] {
      if (m.stash_ && state(m).kind == kind) show(m);
    };
  };
  NavSource source{server.id(), t.group, mediaServerIcon(st.kind),
                   {"home", t.navHome, Icon::Home, page == Page::StashHome, open(showHome)},
                   {{"scenes", t.navScenes, Icon::Film, scenes && !allPins && pin < 0, open(showOwnScenes)},
                    {"performers", t.navPerformers, Icon::People,
                     page == Page::StashPerformers || page == Page::StashPerformer, open(showPerformers)},
                    {"studios", t.navStudios, Icon::Building,
                     page == Page::StashStudios || page == Page::StashStudio, open(showStudios)}}};
  source.initial = "scenes";
  source.detail = NavSource::Detail::Shortcuts;
  source.children.reserve(source.children.size() + st.pins.size() + (hasAllPins ? 1 : 0));
  for (int i = 0; i < count; ++i) {
    const auto& p = st.pins[i];
    source.children.push_back({p.sidebarId(), p.name, Icon::Pin, pin == i,
                               open([id = p.id](Impl& menu) { openPin(menu, id); })});
  }
  if (hasAllPins)
    source.children.push_back({"pins", stashPrinted(t.allPins, count), Icon::Pin, allPins,
                               open([](Impl& menu) { showFull(menu, StashFull::Pins); })});
  return source;
}

// After first-run setup's Not now, with no server set up: one "Use Stash?"
// card above Settings, its box ending at `bottom`. Connect Stash (or its
// title) opens Settings where a server is chosen; × hides it. Either way
// it is gone for good.
void StashPages::layoutCard(Impl& m, double x, double w, double bottom) {
  const SetupStrings& t = strings().setup;
  constexpr double h = 124;
  const double y = bottom - h;
  m.navigation_.stashCardY = y;
  auto connect = [&m] {
    m.showStashSettings();
    return command(MenuCommand::StashCard)();
  };
  // Its title as a section of the navigation, a place's height.
  Button& title = m.navRow(t.useStash, Icon::Stash, false, y + 6, false, nullptr);
  title.w = w - kPlaceRowH - 8;
  title.h = kPlaceRowH;
  title.action = connect;
  Button& close = m.addRound(Menu::Impl::Icon::Close, t.dontAsk, command(MenuCommand::StashCard),
                             x + w - kPlaceRowH - 4, y + 6, kPlaceRowH);
  close.panel = kBrowser;
  close.bare = true;
  Button go = m.textButton(t.connectStash, Menu::Impl::Icon::None, connect, true);
  go.panel = kBrowser;
  go.x = x + 20;
  go.y = y + 6 + kPlaceRowH + 10;
  go.h = kPlaceRowH;
  go.fontSize = 24;
  m.buttons_.push_back(go);
}

// A saved server's Sign in action can skip the address. Opening the editor
// leaves the active server and the caller's selection alone.
void StashPages::editServer(Impl& m, int field, ServerKind kind) {
  if (!m.stashMenu_) attach(m);
  StashMenu& st = state(m);
  const auto* saved = savedServer(*m.view_.stash, *m.view_.otherServers, kind);
  st.draft[kStashAddress] = saved ? saved->url : std::string();
  st.draftUnverified = saved && saved->unverified() ? saved->unverifiedHost : std::string();
  st.draftKind = kind;
  st.foundOther.clear();
  serverStep(m, saved && mediaServer(kind).abilities().signIn ? field : kStashAddress);
  st.typing = StashMenu::Typing::Server;
  m.editing_ = true;
  m.settingsPages_.panel = Menu::Impl::SettingsPanel::ServerEditor;
  m.pageScroll_ = 0;
  m.settingsPages_.section = SettingsSection::MediaServers;
}

void StashPages::editServer(Impl& m, int field) { editServer(m, field, m.view_.stash->kind); }

// Both enabling a saved setup and finishing the editor can switch the
// active library. Confirm the actual kind found by the server check.
MenuCommand StashPages::connectServer(Impl& m, MenuCommand command) {
  const auto kind = static_cast<ServerKind>(static_cast<int>(command.value));
  const StashSettings& current = *m.view_.stash;
  if (current.enabled && !current.url.empty() && current.kind != kind) {
    m.settingsPages_.pendingServer = std::move(command);
    m.openDialog(Dialog::ConfirmLibrary, "");
    return {};
  }
  return acceptServer(m, std::move(command));
}

MenuCommand StashPages::acceptServer(Impl& m, MenuCommand command) {
  const auto kind = static_cast<ServerKind>(static_cast<int>(command.value));
  if (m.stashMenu_) {
    state(m).foundOther.clear();
    if (command.type == MenuCommand::SetStashServer && (command.option & 2))
      state(m).foundOther = mediaServer(kind).name();
  }
  if (savedServer(*m.view_.stash, *m.view_.otherServers, kind))
    m.settingsPages_.servers.manage(kind);
  m.pageScroll_ = 0;
  m.dirty_ = true;
  return command;
}

void StashPages::forgetServer(Impl& m, ServerKind kind) {
  m.settingsPages_.pendingServer = {MenuCommand::ForgetServer, static_cast<double>(kind)};
  m.openDialog(Dialog::ConfirmLibrary, "");
}

void StashPages::confirmServer(Impl& m) {
  const auto& pending = m.settingsPages_.pendingServer;
  const bool switching = pending.type != MenuCommand::ForgetServer;
  const auto& t = m.text();
  const auto& s = t.stashSetup;
  const auto kind = static_cast<ServerKind>(static_cast<int>(pending.value));
  const char* name = mediaServer(kind).name();
  auto close = [&m] { m.closeDialog(); return MenuCommand{}; };
  DialogLayout dialog(m, 800);
  dialog.title(stashPrinted(switching ? s.switchTitle : t.network.forgetTitle, name), mediaServerIcon(kind), close);
  if (switching)
    dialog.line(stashPrinted(s.switchHint, mediaServer(m.view_.stash->kind).name()));
  else
    dialog.line(s.forgetHint);
  dialog.button(m.textButton(t.cancel, Icon::None, close));
  auto confirm = m.textButton(switching ? stashPrinted(s.switchTo, name) : t.movieTv.forget, Icon::None,
                              [&m, switching] {
    auto command = std::move(m.settingsPages_.pendingServer);
    m.closeDialog();
    if (switching) return acceptServer(m, std::move(command));
    auto& page = m.settingsPages_.servers;
    page.showList(page.page);
    return command;
  }, switching);
  confirm.danger = !switching;
  dialog.button(std::move(confirm));
}

// Sending to Stash: "1 rating and 3 plays", "2 ratings", "1 play"; a count
// of none is left out.
std::string StashPages::sendCounts(int ratings, int plays) {
  const StashWriteBackStrings& t = strings().stashWriteBack;
  auto count = [](int n, const char* one, const char* many) {
    return n == 0 ? std::string() : n == 1 ? std::string(one) : stashPrinted(many, n);
  };
  return stashJoined({count(ratings, t.oneRating, t.ratings), count(plays, t.play, t.plays)},
                     strings().stash.and_);
}

// Connection, sync and write-back status belong to the active library only.
StashSettingsShown StashPages::settingsShown(Impl& m) {
  const StashStrings& t = strings().stash;
  const StashSettings& s = *m.view_.stash;
  StashSettingsShown shown;
  if (!s.enabled || !m.stash_) return shown;
  if (m.stashMenu_ && !state(m).foundOther.empty())
    shown.foundOther = stashPrinted(strings().stashSetup.foundOther, state(m).foundOther);
  shown.connected = true;

  // What the copy in use holds, and how the last sync went.
  const StashStatus& status = m.stash_->status();
  const StashCatalog* c = catalog(m);
  if (c) {
    const StashCatalogStats& stats = c->stats();
    shown.scenes = stashScenes(stats.stashScenes);
    shown.counts =
        stats.streamed > 0
            ? stashPrinted(t.statusStreamed, stashNumber(stats.stashScenes), stashNumber(stats.listed),
                           stashNumber(stats.streamed), stashNumber(stats.libraryMatched),
                           stashNumber(stats.libraryVideos))
            : stashPrinted(t.status, stashNumber(stats.stashScenes), stashNumber(stats.listed),
                           stashNumber(stats.libraryMatched), stashNumber(stats.libraryVideos));
  }
  const bool synced = status.lastSync > 0 || (c && c->syncedAt() > 0);
  const StashStatus::Failed* failed = status.failed();
  const StashProblem problem = failed ? failed->problem : StashProblem::None;
  // What a sync that worked couldn't keep is said as a failure is.
  const std::string error = failed           ? failed->error
                            : status.synced() ? status.synced()->notSaved
                                              : std::string();
  shown.syncing = status.syncing() != nullptr;
  // Its certificate isn't trusted: said in a few words (Sync now's tooltip
  // the rest), and Sync now asks whether to connect anyway.
  shown.certificate = problem == StashProblem::Certificate;
  // Stash has a login the app hasn't signed in to: Sign in.
  shown.signIn = problem == StashProblem::NeedsSignIn || problem == StashProblem::KeyRefused;
  if (const StashStatus::Syncing* syncing = status.syncing()) {
    shown.state = stashSyncStep(*syncing);
    shown.lamp = Lamp::Busy;
  } else if (shown.certificate) {
    shown.state = strings().stashSetup.untrustedStatus;
    shown.lamp = Lamp::Failed;
  } else if (failed || !error.empty()) {
    shown.state = error;
    shown.lamp = Lamp::Failed;
  } else if (synced) {
    shown.state = stashPrinted(t.synced, stashAgo(status.lastSync > 0 ? status.lastSync : c->syncedAt()),
                               c ? c->version() : status.version);
    shown.lamp = Lamp::Ok;
  } else {
    shown.state = c ? t.notSynced : t.loadingCopy;
  }
  shown.firstSync = !c && shown.syncing;

  // Write-back: what waits or was sent, and what went wrong.
  if (const StashWriteBack* writeBack = s.writeBack ? m.stash_->writeBack() : nullptr) {
    const StashWriteBackStrings& wb = strings().stashWriteBack;
    const StashWriteBackStatus& a = writeBack->status();
    if (a.waitingRatings || a.waitingPlays)
      shown.writeBackLine = stashPrinted(wb.waiting, sendCounts(a.waitingRatings, a.waitingPlays));
    else if (a.sentRatings || a.sentPlays)
      shown.writeBackLine = stashPrinted(wb.sent, sendCounts(a.sentRatings, a.sentPlays));
    if (!a.error.empty()) shown.writeBackLine += (shown.writeBackLine.empty() ? "" : " · ") + a.error;
  }
  return shown;
}

Menu::Impl::Action StashPages::syncAction(Impl& m, const StashSettingsShown& shown) {
  const auto& t = m.text();
  if (!shown.certificate)
    return {t.stash.syncNow, t.stash.tipSync, command(MenuCommand::SyncStash), shown.syncing};
  return {t.stash.syncNow, t.stashSetup.untrustedTip, [&m] {
    m.openDialog(Dialog::StashCertificate, stashHost(m.view_.stash->url));
    return MenuCommand{};
  }};
}

void StashPages::savedRow(Impl& m, GroupLayout& group, const StashSettings& saved,
                          const StashSettingsShown& shown, bool selected) {
  const auto& t = m.text();
  const auto kind = saved.kind;
  const auto* name = mediaServer(kind).name();
  auto lamp = ServerLamp::Idle;
  std::string detail = t.off;
  std::vector<Action> actions;
  if (saved.enabled) {
    detail = shown.state.empty() ? t.movieTv.connecting : shown.state;
    if (shown.signIn) {
      lamp = ServerLamp::Failed;
      detail = t.movieTv.signInRequired;
      actions.push_back({t.network.signIn, shown.state, [&m, kind] {
        m.settingsPages_.servers.manage(kind);
        m.openList_.close();
        editServer(m, kStashUser, kind);
        return MenuCommand{};
      }});
    } else if (shown.lamp == Lamp::Failed) {
      lamp = ServerLamp::Failed;
      auto retry = syncAction(m, shown);
      retry.label = t.movieTv.retry;
      if (!shown.certificate) retry.tooltip = detail;
      actions.push_back(std::move(retry));
    } else if (shown.lamp == Lamp::Ok) {
      lamp = ServerLamp::Online;
      detail = t.movieTv.connected;
    } else {
      lamp = ServerLamp::Busy;
      if (shown.connected && !shown.syncing) actions.push_back(syncAction(m, shown));
    }
  }
  actions.push_back(ServerSettings::manage(m, kind, name));
  ServerSettings::row(m, group, mediaServerIcon(kind), name, detail, lamp, selected, actions);
}

void StashPages::manageServer(Impl& m, PageLayout& page, const StashSettings& saved,
                              const StashSettingsShown& shown) {
  const ServerKind kind = saved.kind;
  const char* name = mediaServer(kind).name();
  const auto& t = m.text();
  const auto& setup = t.stashSetup;
  auto group = ServerSettings::details(m, page, name);
  ServerSettings::toggle(m, group, t.movieTv.enabled, saved.enabled, [&m, kind, on = saved.enabled] {
    if (on) return MenuCommand{MenuCommand::UseServer, -1};
    return connectServer(m, {MenuCommand::UseServer, static_cast<double>(kind)});
  });
  const bool signIn = saved.enabled && shown.signIn;
  ServerSettings::linkRow(m, group, Icon::Storage, setup.address, saved.url,
                          {signIn ? t.network.signIn : setup.edit, saved.url, [&m, kind, signIn] {
    editServer(m, signIn ? kStashUser : kStashAddress, kind);
    return MenuCommand{};
  }});
  if (!saved.enabled) {
    group.note(stashPrinted(setup.offHint, name), true);
  } else if (signIn) {
    group.note(shown.state.empty() ? t.movieTv.signInRequired : shown.state, true, 4);
  } else if (shown.connected) {
    auto open = [&m](Dialog dialog) {
      return [&m, dialog] {
        m.openDialog(dialog, "");
        return MenuCommand{};
      };
    };
    ServerSettings::linkRow(m, group, Icon::Library, shown.scenes.empty() ? t.stash.navScenes : shown.scenes,
                            shown.state, syncAction(m, shown));
    ServerSettings::linkRow(m, group, Icon::Folder, t.stash.folders, folderSummary(m),
                            {setup.chooseFolders, t.stash.foldersHint, open(Dialog::StashFolders)});
    const auto display = stashJoined({saved.covers ? setup.covers : setup.thumbnails,
                                      saved.titles ? setup.titles : setup.fileNames});
    ServerSettings::linkRow(m, group, Icon::Settings, setup.display, display,
                            {setup.edit, "", open(Dialog::StashDisplay)});
    const auto& status = shown.writeBackLine;
    ServerSettings::linkRow(m, group, Icon::ArrowRight, t.stashWriteBack.group,
                            status.empty() ? (saved.writeBack ? t.on : t.off) : status,
                            {t.movieTv.review, status, open(Dialog::StashSend)});
    if (shown.firstSync) group.note(setup.firstSync, true);
    else if (!shown.foundOther.empty()) group.note(shown.foundOther, true);
  }
  ServerSettings::footer(m, group, kind);
}

// Keep the keyboard in place when the server asks for a login.
void StashPages::layoutServerEditor(Impl& m) {
  StashMenu& st = state(m);
  const MediaServer& server = mediaServer(st.draftKind);
  const Strings& text = stringsNamed(server.name());
  const NetworkStrings& network = text.network;
  const bool address = st.field == kStashAddress;
  const bool busy = st.save.connecting();
  const std::string title = address ? text.stash.editTitle : stashPrinted(network.signInTitle, server.name());
  auto cancel = [&m] {
    stopEditing(m);
    return MenuCommand{};
  };
  constexpr double width = 940, right = kPageCenterX + width / 2;
  PageLayout page(m, text.settings, text.movieTv.mediaServers);
  auto group = page.groupAt(0, right - width, PageLayout::kTop, width, title);
  m.groups_.back().icon = mediaServerIcon(st.draftKind);
  Button& close = m.addRound(Icon::Close, text.cancel, cancel, right - kit::kGroupTitle - kit::kGroupPadX,
                             PageLayout::kTop, kit::kGroupTitle);
  close.panel = kBrowser;
  close.bare = true;

  auto field = [&](int i, const char* label) {
    const auto line = group.room(34);
    m.addLabel(line.x + kit::kSpace, line.y, line.w - 2 * kit::kSpace, line.h, label, kit::kRowSize);
    Field f;
    f.typing = st.field == i;
    f.action = [&m, i] {
      state(m).field = i;
      return MenuCommand{};
    };
    if (i == kStashPassword && !st.showPassword) {
      for (const char c : st.draft[i])
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) f.text += "•";
    } else {
      f.text = st.draft[i];
    }
    if (i == kStashAddress) f.example = f.tooltip = text.stashSetup.serverHint;
    if (i == kStashPassword) {
      f.inner = st.showPassword ? text.hide : network.show;
      f.innerAction = [&m] {
        state(m).showPassword = !state(m).showPassword;
        return MenuCommand{};
      };
    }
    const auto box = group.room(kit::kRowH);
    m.addField(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, f);
  };
  if (address) {
    field(kStashAddress, text.stashSetup.address);
    if (!m.setupShown()) group.note(text.setup.addressText);
  } else {
    group.note(st.draft[kStashAddress], true, 1);
    field(kStashUser, network.fields[1]);
    field(kStashPassword, network.fields[2]);
    if (!st.save.error()) group.note(text.stashSetup.signInHint, true, 2);
  }
  if (draftUnverified(m)) {
    Button& verify = group.button(text.stashSetup.verify, [&m] {
      state(m).draftUnverified.clear();
      state(m).save.edit();
      m.dirty_ = true;
      return MenuCommand{};
    }).control();
    verify.part = PartKind::Stash;
    verify.look = static_cast<int>(StashLook::Warning);
    verify.w += 42;
    verify.tooltip = stashPrinted(text.stashSetup.unverified, st.draftUnverified);
  }
  if (const auto error = st.save.error())
    group.note(*error, true, 3).control().lamp = static_cast<int>(Lamp::Failed);

  const bool blocked = busy || !st.canSubmitServer();
  Action back{text.cancel, "", cancel};
  if (!address) back = {text.back, "", [&m] {
    serverStep(m, kStashAddress);
    return MenuCommand{};
  }};
  const char* go = address ? network.connect : network.signIn;
  if (busy) go = address ? text.setup.connecting : network.signingIn;
  const size_t first = m.buttons_.size();
  group.buttons({back, {go, "", [&m] { return saveServer(m); }, blocked, true}});
  const Button& last = m.buttons_.back();
  const double shift = right - kit::kSpaceEdge - last.x - last.w;
  for (size_t i = first; i < m.buttons_.size(); ++i)
    if (m.buttons_[i].y == last.y) m.buttons_[i].x += shift;
  group.room(8);
  if (!m.setupShown()) m.layoutKeyboard();
}

// Like an SFTP server's changed key: Don't connect is the one selected.
// Connecting anyway saves the server's fields as they are (or as typed, in
// the editor) with its certificate accepted unverified, and syncs.
void StashPages::layoutCertificateDialog(Impl& m, std::vector<Menu::Impl::Button>& row) {
  row.push_back(m.textButton(strings().network.dontConnect, Menu::Impl::Icon::None, [&m] {
    m.closeDialog();
    return MenuCommand{};
  }, true));
  Menu::Impl::Button connect = m.textButton(strings().stashSetup.connectUnverified, Menu::Impl::Icon::None, [&m] {
    const std::string host = m.dialogPath_;
    m.closeDialog();
    const bool editing = m.settingsPages_.panel == SettingsPanel::ServerEditor;
    const std::string& url = editing ? state(m).draft[kStashAddress] : m.view_.stash->url;
    if (host.empty() || stashHost(url) != host) return MenuCommand{};
    if (!editing) editServer(m, kStashAddress);
    state(m).draftUnverified = host;
    state(m).save.edit();
    return editing ? saveServer(m) : serverCommand(m, savedKey(m));
  });
  connect.danger = true;
  row.push_back(connect);
}
