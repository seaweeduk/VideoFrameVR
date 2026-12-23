// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_style.h"

#include "file_util.h"
#include "menu_stash.h"
#include "stash.h"
#include "stash_http.h"

#include <algorithm>
#include <ctime>

// What the core menu calls for Stash: setting it, the frame's update, and
// the text its keyboard types (menu.h's thin hooks).

const StashCatalog* StashPages::catalog(const Impl& m) {
  return m.stash_ ? m.stash_->catalog().get() : nullptr;
}

// Menu::setStash() (menu_stash_covers.cpp): Stash on, or anew.
void StashPages::attach(Impl& m) {
  if (!m.stashMenu_) m.stashMenu_ = std::make_unique<StashMenu>();
  // Another kind of server than the last: its ids are its own, so nothing
  // chosen on the last one is kept (lists, positions, its pinned lists).
  if (const ServerKind kind = m.stash_ ? m.stash_->settings().kind : m.stashMenu_->kind;
      kind != m.stashMenu_->kind) {
    std::string foundOther = std::move(m.stashMenu_->foundOther);  // Settings still says so
    *m.stashMenu_ = StashMenu();
    m.stashMenu_->kind = kind;
    m.stashMenu_->foundOther = std::move(foundOther);
  }
  StashMenu& st = state(m);
  st.host = browseHost(m);
  // A new Stash: its catalogs are counted anew, so whatever a page made from
  // the last one's is made again (the choices and positions stay).
  st.catalogGeneration = ~0ull;
  st.libraryGeneration = ~0ull;
  st.stale = true;
  st.fullStale = true;
  st.shownCatalog = st.shownLibrary = ~0ull;
  StashPerformersState& ps = st.performers;
  ps.catalogGeneration = ps.libraryGeneration = ~0ull;
  ps.statsCatalog = ps.statsLibrary = ~0ull;
  ps.stale = true;
  StashSceneTab& d = st.sceneTab;
  d.similar.madeFor.reset();
  d.count.madeFor.reset();
  d.shown.reset();
  staleHome(m);
  staleStudios(m);
  if (st.pinState == StashMenu::PinState::Unloaded && !st.pendingPins.valid()) {
    auto done = std::make_shared<std::promise<LoadedStashPins>>();
    st.pendingPins = done->get_future();
    queueConfigWork([done, kind = st.kind] { done->set_value(loadStashPins(kind)); });
  }
}

void StashPages::leaveSettings(Impl& m) {
  if (!m.stashMenu_) return;
  StashMenu& st = state(m);
  st.foundOther.clear();
  if (m.settingsPages_.panel == SettingsPanel::ServerEditor) endSave(m);
}

void StashPages::showPerformerAgain(Impl& m) { showPerformer(m, state(m).performer); }

void StashPages::showStudioAgain(Impl& m) { showStudio(m, state(m).studio); }

// Each frame: redraws for a new catalog, a sync's state, changed settings
// or the library's changed ratings and plays, where they show.
void StashPages::update(Impl& m) {
  StashMenu& st = state(m);
  if (st.pendingPins.valid() &&
      st.pendingPins.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto loaded = st.pendingPins.get();
    st.pins = std::move(loaded.pins);
    st.pinState = loaded.newIds ? StashMenu::PinState::NewIds : StashMenu::PinState::Ready;
    st.stale = st.fullStale = true;
    staleHome(m);
    m.dirty_ = true;
  }
  const StashSettings& s = *m.view_.stash;
  const bool scenes = m.stashListPage(), settings = m.page_ == Menu::Impl::Page::Settings;
  const bool performer = m.page_ == Menu::Impl::Page::StashPerformer;
  if (!st.settingsTaken) {
    st.settingsTaken = true;
    st.list.format = s.format;
    st.list.sort = s.scenesSort;
    st.list.descending = s.scenesDescending;
    st.seed = static_cast<uint64_t>(std::time(nullptr));
    st.performers.sort = s.performersSort;
    st.performers.descending = s.performersDescending;
    st.stale = true;
  }
  if (s.malePerformers != st.settings.malePerformers) st.stale = true;
  if (s.sections != st.settings.sections || s.hiddenSections != st.settings.hiddenSections ||
      s.subgroups != st.settings.subgroups || s.hiddenSubgroups != st.settings.hiddenSubgroups) {
    st.stale = true;
    if (scenes) m.dirty_ = true;
  }
  if (s.malePerformers != st.settings.malePerformers || s.titles != st.settings.titles ||
      s.covers != st.settings.covers) {
    if (scenes) m.dirty_ = true;
  }
  if (s.writeBack != st.settings.writeBack && m.page_ == Menu::Impl::Page::Info)
    m.dirty_ = true;  // Edit tags
  if (st.settings != s) st.settings = s;
  const StashStatus& now = m.stash_->status();
  if (!(now.phase == st.status.phase) || now.lastSync != st.status.lastSync ||
      now.scenes != st.status.scenes || now.libraryMatched != st.status.libraryMatched) {
    st.status = now;
    // ... and the pages waiting for a first copy say what the sync does.
    if (settings || m.setupShown() || (m.stashPage() && !catalog(m))) m.dirty_ = true;
  }
  const long minute = static_cast<long>(std::time(nullptr) / 60);  // "synced 2 min ago"
  if (minute != st.minute) {
    st.minute = minute;
    if (settings) m.dirty_ = true;
  }
  if (m.stash_->generation() != st.shownCatalog) {
    st.shownCatalog = m.stash_->generation();
    if (scenes || settings || m.page_ == Menu::Impl::Page::StashStudio) m.dirty_ = true;
  }
  if (m.library_ && m.library_->generation() != st.shownLibrary) {
    st.shownLibrary = m.library_->generation();
    if (m.page_ == Menu::Impl::Page::StashPerformers || m.page_ == Menu::Impl::Page::StashStudios ||
        m.page_ == Menu::Impl::Page::StashStudio)
      m.dirty_ = true;  // plays and ratings: the cards, their order, a studio's band and the rail
    else if (performer)  // ... and her history beside her scenes
      m.browserChanged(std::min(m.list_.top, st.performers.profileTop) - 4, m.list_.bottom + 4);
    else if (scenes)
      m.browserChanged(m.list_.top - 4, m.list_.bottom + 4);  // ratings and plays
  }
  // Write-back status in Settings and the review dialog.
  const StashWriteBack* w = m.stash_->writeBack();
  const auto shown = [&](const StashWriteBackStatus& a, const StashSendPlan& p) {
    const StashWriteBackStatus& b = st.shownWriteBackStatus;
    return st.shownWriteBack && a.waitingRatings == b.waitingRatings &&
           a.waitingPlays == b.waitingPlays && a.sentRatings == b.sentRatings &&
           a.sentPlays == b.sentPlays && a.error == b.error && p.state == st.shownSendState &&
           p.error == st.shownSendError;
  };
  if (w ? !shown(w->status(), w->sendPlan()) : st.shownWriteBack) {
    st.shownWriteBack = w != nullptr;
    st.shownWriteBackStatus = w ? w->status() : StashWriteBackStatus{};
    st.shownSendState = w ? w->sendPlan().state : StashSendPlan::State::None;
    st.shownSendError = w ? w->sendPlan().error : std::string();
    if (settings) m.dirty_ = true;
  }
  updateSceneDetails(m);
  // Her portrait and her co-stars' beside the list, as they arrive.
  if (performer && st.performers.waiting && m.stash_->imagesArrived())
    m.browserChanged(st.performers.profileTop - 4, st.performers.profileBottom + 4);
  // A studio's logo above its scenes, once it is there.
  if (m.page_ == Menu::Impl::Page::StashStudio && st.bandPending && m.stash_->imagesArrived()) {
    st.bandPending = false;
    m.browserChanged(0, m.list_.top);
  }
}

const std::string& StashPages::typed(const Impl& m) {
  static const std::string none;
  if (!m.stashMenu_) return none;
  const StashMenu& st = *m.stashMenu_;
  switch (st.typing) {
    case StashMenu::Typing::Search:
      return st.list.text;
    case StashMenu::Typing::FullSearch:
      return st.full ? st.full->search : none;
    case StashMenu::Typing::PinName:
      return st.renaming ? st.pins[*st.renaming].name : none;
    case StashMenu::Typing::Server:
      return st.draft[st.field];
    case StashMenu::Typing::Performers:
      return st.performers.text;
    case StashMenu::Typing::Studios:
      return st.studioSearch;
    case StashMenu::Typing::Tags:
      return st.sceneTab.editing ? st.sceneTab.editing->search : none;
  }
  return none;
}

void StashPages::setText(Impl& m, const std::string& text) {
  StashMenu& st = state(m);
  switch (st.typing) {
    case StashMenu::Typing::Search:
      if (text == st.list.text) return;
      st.list.text = text;
      resultsChanged(m);
      break;
    case StashMenu::Typing::FullSearch:
      if (st.full) st.full->search = text;
      st.fullStale = true;
      m.list_.offset = 0;
      m.list_.fraction = 0;
      break;
    case StashMenu::Typing::PinName:
      if (st.renaming) st.pins[*st.renaming].name = text;
      break;
    case StashMenu::Typing::Server: {
      if (text == st.draft[st.field] || text.find_first_of("\r\n") != std::string::npos) return;
      const bool unverified = draftUnverified(m);
      const bool ready = st.canSubmitServer();
      const bool dropped = st.save.connecting() || st.save.error();
      st.save.edit();
      st.draft[st.field] = text;
      if (dropped || ready != st.canSubmitServer() || draftUnverified(m) != unverified)
        m.dirty_ = true;
      else
        m.typedChanged();
      return;
    }
    case StashMenu::Typing::Performers:
      if (text == st.performers.text) return;
      st.performers.text = text;
      st.performers.stale = true;
      m.list_.offset = 0;
      m.list_.fraction = 0;
      break;
    case StashMenu::Typing::Studios:
      if (text == st.studioSearch) return;
      st.studioSearch = text;
      m.list_.offset = 0;
      m.list_.fraction = 0;
      break;
    case StashMenu::Typing::Tags:
      if (!st.sceneTab.editing || text == st.sceneTab.editing->search) return;
      st.sceneTab.editing->search = text;
      m.side_.position = 0;
      break;
  }
  m.dirty_ = true;
}

bool StashMenu::canSubmitServer() const {
  if (draft[kStashAddress].find_first_not_of(" \t") == std::string::npos) return false;
  return !signingIn() || (!draft[kStashUser].empty() && !draft[kStashPassword].empty());
}

// A saved key belongs to one exact address, even on an inactive server.
std::string StashPages::savedKey(Impl& m) {
  const StashMenu& st = state(m);
  const auto* saved = savedServer(*m.view_.stash, *m.view_.otherServers, st.draftKind);
  return saved && saved->url == st.draft[kStashAddress] ? saved->apiKey : std::string();
}

// Only the address and the certificate choice survive Back.
void StashPages::serverStep(Impl& m, int field) {
  StashMenu& st = state(m);
  endSave(m);
  st.field = field;
  m.dirty_ = true;
}

// The server's fields as SetStashServer takes them: the URL and the API key,
// one per line (not the user name and password), with the kind of server it
// was found to be; the editor closes.
MenuCommand StashPages::serverCommand(Impl& m, const std::string& key, bool other) {
  StashMenu& st = state(m);
  MenuCommand c;
  c.type = MenuCommand::SetStashServer;
  c.path = st.draft[kStashAddress] + "\n";
  if (!other && mediaServer(st.draftKind).abilities().signIn) c.path += key;
  c.option = (draftUnverified(m) ? 1 : 0) | (other ? 2 : 0);
  c.value = static_cast<int>(st.draftKind);
  endSave(m);
  closeServerEditor(m);
  return connectServer(m, std::move(c));
}

// Drop the request and any credentials, including the keyboard's last copy.
void StashPages::endSave(Impl& m) {
  StashMenu& st = state(m);
  st.save.edit();
  st.draft[kStashUser].clear();
  st.draft[kStashPassword].clear();
  st.showPassword = false;
  m.cursor_ = {};
}

std::optional<std::string> StashMenu::ServerSave::error() const {
  if (const Failed* f = std::get_if<Failed>(&state_)) return f->error;
  return std::nullopt;
}

std::optional<StashSignIn> StashMenu::ServerSave::answer() {
  Connecting* c = std::get_if<Connecting>(&state_);
  if (!c || c->answer.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
  const SignIn r = c->answer.get();
  state_ = Editing{};
  return r;
}

bool StashPages::draftUnverified(Impl& m) {
  const StashMenu& st = state(m);
  return !st.draftUnverified.empty() && !st.draft[kStashAddress].empty() &&
         stashHost(st.draft[kStashAddress]) == st.draftUnverified;
}

// Enter (or Done): the search keeps its words, a pinned list its new name,
// the server's fields are saved (from the user name, on to the password).
MenuCommand StashPages::submitText(Impl& m) {
  StashMenu& st = state(m);
  if (m.settingsPages_.panel == Menu::Impl::SettingsPanel::ServerEditor) {
    if (st.field == kStashUser) {
      st.field = kStashPassword;
      m.dirty_ = true;
      return {};
    }
    return saveServer(m);
  }
  stopEditing(m);
  return {};
}

// As in first-run setup, a new address must answer before it can replace
// the saved server. Recheck the address if certificate trust changed or
// the last sync suggested a different kind of server.
MenuCommand StashPages::saveServer(Impl& m) {
  StashMenu& st = state(m);
  if (st.save.connecting() || !st.canSubmitServer()) return {};
  const StashSettings& now = *m.view_.stash;
  const bool inUse = now.kind == st.draftKind;
  const bool unverified = draftUnverified(m);
  const StashStatus::Failed* failed = m.stash_ ? m.stash_->status().failed() : nullptr;
  const bool moved = !inUse || st.draft[kStashAddress] != now.url ||
                     unverified != now.unverified() || (failed && failed->otherAnswered);
  if (!st.signingIn() && !moved) return serverCommand(m, savedKey(m));
  auto done = std::make_shared<std::promise<StashMenu::SignIn>>();
  st.save.connect(done->get_future());
  m.services_.signInStash(done, moved, unverified, st.draftKind, st.draft[kStashAddress],
                          st.draft[kStashUser], st.draft[kStashPassword]);
  m.dirty_ = true;
  return {};
}

// A sign-in finished: its key is saved with the other fields, or the editor
// says why not.
void StashPages::updateSignIn(Impl& m) {
  StashMenu& st = state(m);
  const std::optional<StashMenu::SignIn> answer = st.save.answer();
  if (!answer) return;
  const StashMenu::SignIn& r = *answer;
  m.dirty_ = true;
  if (!r.url.empty()) st.draft[kStashAddress] = r.url;
  if (r.untrusted) {
    m.openDialog(Menu::Impl::Dialog::StashCertificate, r.host);
    return;
  }
  if (!r.ok) {
    const auto& t = stringsNamed(mediaServer(st.draftKind).name()).stashSetup;
    st.save.fail(r.refused ? t.wrongLogin : r.error.empty() ? t.unreachable : r.error);
    return;
  }
  // The switch, including any notice about it, still needs confirmation.
  const bool other = r.kind != st.draftKind;
  if (other) {
    // Adding one kind must never silently replace the other kind's setup.
    const auto* saved = savedServer(*m.view_.stash, *m.view_.otherServers, r.kind);
    if (saved && StashAddress(saved->url).server != StashAddress(st.draft[kStashAddress]).server) {
      st.save.fail(m.text().movieTv.wrongServer);
      return;
    }
  }
  st.draftKind = r.kind;
  // Like first-run setup, ask for a login before saving a protected server.
  const auto key = st.signingIn() ? r.apiKey : savedKey(m);
  if (r.needsSignIn && !st.signingIn() && key.empty()) {
    serverStep(m, kStashUser);
    return;
  }
  m.queueCommand(serverCommand(m, key, other));
}

// Escape (or Hide): the same, but the server's fields are left as they were.
void StashPages::stopEditing(Impl& m) {
  StashMenu& st = state(m);
  if (st.typing == StashMenu::Typing::Server) endSave(m);
  endRename(m);
  closeServerEditor(m);
}

// The keyboard goes, and with it the server's editor if open.
void StashPages::closeServerEditor(Impl& m) {
  Menu::Impl::SettingsPanel& panel = m.settingsPages_.panel;
  if (panel == Menu::Impl::SettingsPanel::ServerEditor) panel = Menu::Impl::SettingsPanel::Sections;
  m.editing_ = false;
  m.dirty_ = true;
}

void StashPages::startRename(Impl& m, int pin) {
  StashMenu& st = state(m);
  if (st.renaming == pin) return;  // already: the name typed so far stays
  endRename(m);
  st.renaming = pin;
  st.typing = StashMenu::Typing::PinName;
  m.editing_ = true;
  m.dirty_ = true;
}

void StashPages::endRename(Impl& m) {
  StashMenu& st = state(m);
  if (!st.renaming) return;
  StashPin& pin = st.pins[*st.renaming];
  if (pin.name.empty()) pin.name = stashListName(pin.list, catalog(m));
  st.savePins();
  st.renaming.reset();
  st.typing = StashMenu::Typing::Search;
  m.editing_ = false;
  m.dirty_ = true;
}
