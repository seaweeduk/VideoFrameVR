#include "menu_style.h"

#include "file_util.h"
#include "menu_stash.h"
#include "stash.h"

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
    Menu::Impl::SettingsPanel& panel = m.settingsPages_.panel;  // the send panel was the last one's
    if (panel == Menu::Impl::SettingsPanel::SendPanel) panel = Menu::Impl::SettingsPanel::Sections;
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
  if (!st.pinsLoaded && !st.pendingPins.valid()) {
    auto done = std::make_shared<std::promise<std::vector<StashPin>>>();
    st.pendingPins = done->get_future();
    queueConfigWork([done, kind = st.kind] { done->set_value(loadStashPins(kind)); });
  }
}

void StashPages::leaveSettings(Impl& m) {
  if (!m.stashMenu_) return;
  StashMenu& st = state(m);
  st.foundOther.clear();
  st.save.edit();
}

bool StashPages::showAgain(Impl& m, Menu::Impl::Page page) {
  switch (page) {
    case Menu::Impl::Page::StashHome: showHome(m); return true;
    case Menu::Impl::Page::StashScenes: showScenes(m); return true;
    case Menu::Impl::Page::StashPerformers: showPerformers(m); return true;
    case Menu::Impl::Page::StashPerformer: showPerformer(m, state(m).performer); return true;
    case Menu::Impl::Page::StashStudios: showStudios(m); return true;
    case Menu::Impl::Page::StashStudio: showStudio(m, state(m).studio); return true;
    default: return false;
  }
}

// Each frame: redraws for a new catalog, a sync's state, changed settings
// or the library's changed ratings and plays, where they show.
void StashPages::update(Impl& m) {
  StashMenu& st = state(m);
  if (st.pendingPins.valid() &&
      st.pendingPins.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    st.pins = st.pendingPins.get();
    st.pinsLoaded = true;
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
  if (s.writeBack != st.settings.writeBack && m.page_ == Menu::Impl::Page::StashSceneDetails)
    m.dirty_ = true;  // Edit tags
  if (st.settings != s) st.settings = s;
  const StashStatus& now = m.stash_->status();
  if (!(now.phase == st.status.phase) || now.lastSync != st.status.lastSync ||
      now.scenes != st.status.scenes || now.libraryMatched != st.status.libraryMatched) {
    st.status = now;
    // ... and the pages waiting for a first copy say what the sync does.
    if (settings || (m.stashPage() && !catalog(m))) m.dirty_ = true;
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
  // Write-back's state, shown in the Settings group and the send panel.
  if (m.settingsPages_.panel == Menu::Impl::SettingsPanel::SendPanel && !settings) {
    m.settingsPages_.panel = Menu::Impl::SettingsPanel::Sections;
    m.stash_->closeSend();
  }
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

const std::string& Menu::Impl::stashText() const {
  static const std::string none;
  if (!stashMenu_) return none;
  const StashMenu& st = *stashMenu_;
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
      const bool unverified = draftUnverified(m);
      // A change drops Save's request ("Connecting …" on its button) or the
      // error under the fields.
      const bool changed = text != st.draft[st.field];
      const bool dropped = changed && (st.save.connecting() || st.save.error());
      if (changed) st.save.edit();
      st.draft[st.field] = text;
      m.typedChanged();
      if (dropped || draftUnverified(m) != unverified) m.dirty_ = true;  // ... or Verify certificate comes or goes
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

// The server's fields as SetStashServer takes them: the URL and the API key,
// one per line (not the user name and password), with the kind of server it
// was found to be; the editor closes.
MenuCommand StashPages::serverCommand(Impl& m, bool other) {
  StashMenu& st = state(m);
  MenuCommand c;
  c.type = MenuCommand::SetStashServer;
  c.path = st.draft[0] + "\n" + st.draft[1];
  c.option = (draftUnverified(m) ? 1 : 0) | (other ? 2 : 0);
  c.value = static_cast<int>(st.draftKind);
  endSave(m);
  closeServerEditor(m);
  return c;
}

// Save done with (saved, or the editor left): a request dropped, an error
// gone, and the password typed for it forgotten.
void StashPages::endSave(Impl& m) {
  StashMenu& st = state(m);
  st.save.edit();
  st.draft[kStashPassword].clear();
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
  return !st.draftUnverified.empty() && !st.draft[0].empty() &&
         stashHost(st.draft[0]) == st.draftUnverified;
}

// Enter (or Done): the search keeps its words, a pinned list its new name,
// the server's fields are saved (from the user name, on to the password).
MenuCommand StashPages::submitText(Impl& m) {
  StashMenu& st = state(m);
  if (m.page_ == Menu::Impl::Page::Settings) {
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

// Save and sync: a new address is looked for as setup's Connect does
// (https, http, the server's port), as the kind its fields are for and then
// as each other (findServer()), and saved as it answered, else as typed; so
// is one that answered the last sync as another kind might. With a password
// typed, a server with a login is signed in to there and its key saved with
// the rest (updateSignIn()). A certificate that isn't trusted saves
// nothing: a dialog says so, and offers to connect without verifying it.
// Verifying it again is looked for the same way.
MenuCommand StashPages::saveServer(Impl& m) {
  StashMenu& st = state(m);
  if (st.save.connecting()) return {};
  const StashSettings& now = *m.view_.stash;
  const bool inUse = now.kind == st.draftKind;
  const bool unverified = draftUnverified(m);
  const StashStatus::Failed* failed = m.stash_ ? m.stash_->status().failed() : nullptr;
  const bool other = failed && failed->otherAnswered;
  const bool moved = !inUse || st.draft[0] != now.url || unverified != now.unverified() || other;
  if (st.draft[kStashPassword].empty() && !moved) return serverCommand(m);
  auto done = std::make_shared<std::promise<StashMenu::SignIn>>();
  st.save.connect(done->get_future());
  m.services_.signInStash(done, moved, unverified, st.draftKind, st.draft[0], st.draft[kStashUser],
                          st.draft[kStashPassword]);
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
  if (!r.url.empty()) st.draft[0] = r.url;
  if (r.untrusted) {
    m.openDialog(Menu::Impl::Dialog::StashCertificate, r.host);
    return;
  }
  if (!r.ok) {
    st.save.fail(r.refused ? stashOwnStrings().stashSetup.wrongLogin : r.error);
    return;
  }
  // Another kind answered than the fields were for: that one is set up,
  // and Settings says so.
  const bool other = r.kind != st.draftKind;
  st.draftKind = r.kind;
  // Signed in: empty, Stash has no login and a key would be refused. A
  // server without logins has no key.
  if (!st.draft[kStashPassword].empty() || !mediaServer(r.kind).abilities().signIn)
    st.draft[1] = r.apiKey;
  m.queueCommand(serverCommand(m, other));
  if (other) st.foundOther = mediaServer(r.kind).name();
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
  saveStashPins(st.pins, st.kind);
  st.renaming.reset();
  st.typing = StashMenu::Typing::Search;
  m.editing_ = false;
  m.dirty_ = true;
}
