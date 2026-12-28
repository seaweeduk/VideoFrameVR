// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "app_lock.h"

#include "location.h"
#include "media_server.h"
#include "menu_command.h"
#include "menu_view.h"
#include "movietv.h"
#include "movietv_playback.h"
#include "relay_link.h"
#include "remote.h"
#include "settings.h"
#include "stash_http.h"
#include "stash_stream.h"

#include <glib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <iterator>
#include <random>
#include <set>
#include <utility>

namespace {

constexpr double kAway = 60;  // seconds off the head, or not running, before it locks
constexpr int kFreeTries = 5;

double bootSeconds() {
  timespec t{};
  clock_gettime(CLOCK_BOOTTIME, &t);
  return static_cast<double>(t.tv_sec) + t.tv_nsec * 1e-9;
}

// The wait after the count-th wrong PIN in a row.
double waitAfter(int count) {
  if (count <= kFreeTries) return 0;
  constexpr double kWaits[] = {30, 60, 5 * 60, 15 * 60};
  return kWaits[std::min<size_t>(count - kFreeTries - 1, std::size(kWaits) - 1)];
}

bool validPin(const std::string& digits) {
  return digits.size() >= AppLock::kMinDigits && digits.size() <= AppLock::kMaxDigits &&
         std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string sha256(const std::string& text) {
  gchar* hex = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text.c_str(), static_cast<gssize>(text.size()));
  std::string sum = hex;
  g_free(hex);
  return sum;
}

// As settings.conf keeps it: "salt:SHA-256 of salt and digits", in hex.
std::string hashed(const std::string& digits) {
  std::random_device random;
  char salt[33];
  for (int i = 0; i < 4; ++i) std::snprintf(salt + 8 * i, 9, "%08x", static_cast<unsigned>(random()));
  return std::string(salt) + ":" + sha256(salt + digits);
}

// Stash's or XBVR's: one at a time is used, and they are one choice.
constexpr const char* kStash = "stash";
constexpr const char* kRelay = "relay";

bool sameText(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
           return x == y || std::tolower(x) == std::tolower(y);
         });
}

// The service a location belongs to, "" for files: its own id, a server's
// item or its download, Stash's scenes and links to its address, what names
// a video that Relay opened.
std::string_view serviceOf(std::string_view location, const Settings& settings) {
  if (location.substr(0, 1) == "/" || remote::isRemote(location)) return {};
  if (isStashScene(location) || isStashSource(location)) return kStash;
  if (location.rfind(relay::kIssuerPrefix, 0) == 0) return kRelay;
  constexpr std::string_view kDownload = "movietv:";
  if (isMovieTvItem(location) || location.substr(0, kDownload.size()) == kDownload) {
    location.remove_prefix(location.find_first_not_of('/', location.find(':') + 1));
    return location.substr(0, location.find('/'));
  }
  if (location.find("://") != std::string_view::npos) {
    const std::string host = linkHost(std::string(location));
    auto its = [&](const StashSettings& s) { return !s.url.empty() && sameText(stashHost(s.url), host); };
    const bool any = its(settings.stash) ||
                     std::any_of(settings.otherServers.begin(), settings.otherServers.end(), its);
    return any ? std::string_view(kStash) : std::string_view();
  }
  for (const MediaServer* server : mediaServers())
    if (location == server->id()) return kStash;
  return location;
}

// Where a file's or folder's path starts, after a remote one's scheme and computer.
size_t pathStart(std::string_view location) {
  return remote::isRemote(location) ? std::min(location.find('/', location.find("://") + 3), location.size()) : 0;
}

// A folder, file or computer as they are compared: "/a/../b/" is "/b", and
// "nas.local" is "nas".
std::string plain(std::string_view location) {
  const size_t start = pathStart(location);
  std::string computer(location.substr(0, start)), path(location.substr(start));
  constexpr std::string_view kLocal = ".local";
  if (computer.size() > kLocal.size() && sameText(std::string_view(computer).substr(computer.size() - kLocal.size()), kLocal))
    computer.resize(computer.size() - kLocal.size());
  if (path.find("/.") != std::string::npos || path.find("//") != std::string::npos)
    path = std::filesystem::path(path).lexically_normal().string();
  if (!path.empty() && path.back() == '/' && path.size() + start > 1) path.pop_back();
  return computer + path;
}

// Whole parts of a path only (Films and Films2 are siblings). A share's
// names don't tell their case apart.
bool under(std::string_view path, std::string_view folder) {
  if (folder.empty() || path.size() < folder.size()) return false;
  const std::string_view start = path.substr(0, folder.size());
  if (start != folder && !(remote::isRemote(folder) && sameText(start, folder))) return false;
  return path.size() == folder.size() || folder.back() == '/' || path[folder.size()] == '/';
}

}  // namespace

AppLock::AppLock(Settings& settings, Offline& offline) : settings_(settings), offline_(offline) {
  if (settings_.appLockPin.empty()) {  // deleted from settings.conf: what belongs to it goes too
    settings_.appLockWrongTries = 0;
    settings_.lockedSources.clear();
  } else {
    if (settings_.lockedSources.empty()) state_ = Locked{};
    else state_ = Hiding{};
    startWait();
  }
  for (const remote::Server& server : remote::servers()) alias(server.root, server.name);
  chosenChanged();
}

bool AppLock::hides(std::string_view location) const {
  if (!hiding() || location.empty()) return false;
  if (const std::string_view service = serviceOf(location, settings_); !service.empty())
    return std::find(chosen_.begin(), chosen_.end(), service) != chosen_.end();
  const std::vector<std::string> known = forms(location);
  for (const std::string& form : known) {
    const std::string host = remote::host(form);
    for (const std::string& folder : chosen_)
      if (under(form, folder) ||  // or anything on a chosen computer, over SMB and SFTP
          (!host.empty() && pathStart(folder) == folder.size() && remote::host(folder) == host))
        return true;
  }
  // A copy goes by its source too. Several downloads can share one.
  static const std::string kCopies = std::string("/") + Offline::kFolder + "/";
  bool copy = false;
  for (const std::string& form : known) {
    if (form[0] != '/' || form.find(kCopies) == std::string::npos) continue;
    for (const Offline::Download& d : offline_.downloads()) {
      if (d.path.empty()) continue;
      const bool beside = std::find(d.subtitles.begin(), d.subtitles.end(), form) != d.subtitles.end() ||
                          (d.movie && !d.movie->assets.empty() &&
                           form.find("/" + d.movie->assets) != std::string::npos);
      if (form != d.path && form != d.path + ".part" && !beside) continue;
      if (!hides(d.source)) return false;
      copy = true;
    }
  }
  return copy;
}

bool AppLock::hides(const OpenRequest& request) const {
  // Relay's are its own, though it can be on Stash's computer.
  if (request.key && serviceOf(request.key->issuer, settings_) == kRelay) return hides(kRelay);
  // A title's address is its server's, also when it plays from its download.
  if (request.movie && request.movie->about->offline) {
    const auto& about = *request.movie->about;
    if (const auto* copy = offline_.findMovie({about.serverId, about.itemId, about.versionId}); copy && hides(*copy))
      return true;
  }
  return hides(request.path) || (request.key && hides(request.key->issuer));
}

bool AppLock::hides(const Offline::Download& d) const {
  return hides(d.source) || hides(d.path.empty() ? d.root + "/" + Offline::kFolder : d.path);
}

std::vector<std::string> AppLock::forms(std::string_view location) const {
  std::vector<std::string> forms{plain(location)};
  for (const auto& [from, to] : aliases_)
    if (under(forms[0], from)) forms.push_back(to + forms[0].substr(from.size()));
  return forms;
}

void AppLock::chosenChanged() {
  chosen_.clear();
  for (const auto& [id, also] : settings_.lockedSources) {
    if (!serviceOf(id, settings_).empty()) {
      chosen_.push_back(id);
      continue;
    }
    for (std::string& form : forms(id)) chosen_.push_back(std::move(form));
    if (!also.empty()) chosen_.push_back(also);
  }
  hideDownloads();
}

void AppLock::hideDownloads() {
  std::set<int64_t> hidden;
  for (const Offline::Download& d : offline_.downloads())
    if (hides(d)) hidden.insert(d.id);
  offline_.hide(std::move(hidden));
}

bool AppLock::chosen(const std::string& id) const {
  return std::any_of(sources().begin(), sources().end(), [&](const auto& source) { return source.id == id; });
}

void AppLock::alias(const std::string& location, const std::string& other) {
  if (location.empty() || other.empty()) return;
  const std::string from = plain(location);
  std::string to = plain(remote::isRemote(location) ? location.substr(0, location.find("://") + 3) + other : other);
  if (from == to) return;
  std::string& known = aliases_[from];
  if (known == to) return;
  known = std::move(to);
  chosenChanged();
}

bool AppLock::choosing() const {
  const std::optional<Entry>* asked = entry();
  return asked && *asked && std::holds_alternative<Choosing>(**asked);
}

// The sources in `lines`, each as settings.conf keeps it, chosen or not any
// more. None left: the whole app.
void AppLock::choose(const std::string& lines, bool lock) {
  std::vector<Settings::LockedSource>& sources = settings_.lockedSources;
  for (size_t at = 0; at < lines.size();) {
    const size_t end = std::min(lines.find('\n', at), lines.size()), tab = std::min(lines.find('\t', at), end);
    std::string id = lines.substr(at, tab - at), also = tab < end ? lines.substr(tab + 1, end - tab - 1) : "";
    at = end + 1;
    if (id.empty()) continue;
    if (const std::string_view service = serviceOf(id, settings_); !service.empty()) id = std::string(service);
    sources.erase(std::remove_if(sources.begin(), sources.end(), [&](const auto& s) { return s.id == id; }),
                  sources.end());
    if (!lock) continue;
    if (also.empty())
      if (const auto known = forms(id); known.size() > 1) also = known.back();
    sources.push_back({id, also});
  }
}

const std::optional<AppLock::Entry>* AppLock::entry() const {
  if (const Off* off = std::get_if<Off>(&state_)) return &off->entry;
  if (const Open* open = std::get_if<Open>(&state_)) return &open->entry;
  if (const Hiding* hiding = std::get_if<Hiding>(&state_)) return &hiding->entry;
  return nullptr;
}

std::optional<AppLock::Entry>* AppLock::entry() {
  return const_cast<std::optional<Entry>*>(std::as_const(*this).entry());
}

bool AppLock::update(Presence presence) {
  Open* open = std::get_if<Open>(&state_);
  if (!open && !waitUntil_) return false;
  const double now = bootSeconds();
  if (waitUntil_ && now >= *waitUntil_) waitUntil_.reset();
  if (!open) return false;
  // Chosen sources stay shown until the padlock or the next start.
  if (!settings_.lockedSources.empty()) {
    open->lastRun = now;
    open->offSince.reset();
    return false;
  }
  // Off the head for a minute, checked also as it is put on again; or the
  // frame loop stopped for a minute (the headset asleep).
  const double off = open->offSince ? now - *open->offSince : 0, away = now - open->lastRun;
  if (off >= kAway || away >= kAway) {
    std::printf("App lock: locked, %s for %.0f s\n",
                off >= kAway ? "the headset was off" : "the app didn't run", std::max(off, away));
    state_ = Locked{};
    said_ = AppLockView::Said::Nothing;
    return true;
  }
  open->lastRun = now;
  if (presence != Presence::TakenOff) open->offSince.reset();
  else if (!open->offSince) open->offSince = now;
  return false;
}

bool AppLock::handle(const MenuCommand& c) {
  std::optional<Entry>* asked = entry();
  switch (c.type) {
    case MenuCommand::SetPin:
      if (std::holds_alternative<Off>(state_)) *asked = AskNew{};
      break;
    case MenuCommand::ManageLock:
      if (asked && !std::holds_alternative<Off>(state_)) *asked = AskCurrent{true};
      break;
    case MenuCommand::UnlockSources:
      if (hiding()) *asked = AskCurrent{};
      break;
    case MenuCommand::LockSources:
      if (!std::holds_alternative<Open>(state_) || settings_.lockedSources.empty()) break;
      std::printf("App lock: sources hidden\n");
      state_ = Hiding{};
      hideDownloads();
      break;
    case MenuCommand::ChangePin:
      if (choosing()) *asked = AskNew{};
      break;
    case MenuCommand::RemovePin:
      if (!choosing()) break;
      std::printf("App lock: PIN removed\n");
      settings_.appLockPin.clear();
      settings_.lockedSources.clear();
      chosenChanged();
      saveSettings(settings_);
      state_ = Off{};
      break;
    case MenuCommand::ChooseSources:
      if (!choosing()) break;
      if (c.path.empty()) settings_.lockedSources.clear();
      else choose(c.path, c.value == 1);
      ++choice_;
      chosenChanged();
      saveSettings(settings_);
      break;
    case MenuCommand::CancelPin:
      if (asked) asked->reset();
      break;
    case MenuCommand::EnterPin: enter(c.path); break;
    default: {
      if (c.type == MenuCommand::None || c.type == MenuCommand::Recenter || c.type == MenuCommand::ToggleMenu ||
          c.type == MenuCommand::Quit)
        return false;
      const bool file = c.type == MenuCommand::OpenFile || c.type == MenuCommand::OpenFileAt ||
                        c.type == MenuCommand::Open || c.type == MenuCommand::LoadSubtitle;
      if (!locked() && !(file && hides(openRequest(c))) && !(c.movie && hides(c.movie->server))) return false;
      std::printf("App lock: %s refused while locked\n", commandName(c.type));
      return true;
    }
  }
  if (c.type != MenuCommand::EnterPin) said_ = AppLockView::Said::Nothing;
  return true;
}

void AppLock::enter(const std::string& digits) {
  std::optional<Entry>* asked = entry();
  if (!validPin(digits) || waiting() || choosing() || (!locked() && !*asked)) return;
  said_ = AppLockView::Said::Nothing;
  if (locked() || std::holds_alternative<AskCurrent>(**asked)) {
    if (!matches(digits)) return wrong();
    right();
    // The App lock page names what is hidden: its PIN unlocks too.
    const bool manage = !locked() && std::get<AskCurrent>(**asked).manage;
    std::printf("App lock: unlocked\n");
    state_ = Open{bootSeconds(), {}, manage ? std::optional<Entry>(Choosing{}) : std::nullopt};
    hideDownloads();
  } else if (std::holds_alternative<AskNew>(**asked)) {
    *asked = AskAgain{digits};
  } else if (std::get<AskAgain>(**asked).first != digits) {
    said_ = AppLockView::Said::Mismatch;
    *asked = AskNew{};
  } else {
    std::printf("App lock: PIN set\n");
    settings_.appLockPin = hashed(digits);
    saveSettings(settings_);
    state_ = Open{bootSeconds(), {}, Choosing{}};
  }
}

bool AppLock::matches(const std::string& digits) const {
  const std::string& kept = settings_.appLockPin;
  const size_t colon = kept.find(':');
  return colon != std::string::npos && sha256(kept.substr(0, colon) + digits) == kept.substr(colon + 1);
}

void AppLock::right() {
  waitUntil_.reset();
  if (settings_.appLockWrongTries == 0) return;
  settings_.appLockWrongTries = 0;
  saveSettings(settings_);
}

void AppLock::wrong() {
  said_ = AppLockView::Said::Wrong;
  ++settings_.appLockWrongTries;
  saveSettings(settings_);
  std::printf("App lock: wrong PIN (%d in a row)\n", settings_.appLockWrongTries);
  startWait();
}

void AppLock::startWait() {
  if (const double wait = waitAfter(settings_.appLockWrongTries); wait > 0) waitUntil_ = bootSeconds() + wait;
}

bool AppLock::waiting() const { return waitUntil_ && bootSeconds() < *waitUntil_; }

void AppLock::fill(MenuView& view) const {
  using Ask = AppLockView::Ask;
  AppLockView& v = view.appLock;
  v.pinSet = !settings_.appLockPin.empty();
  v.sources = !settings_.lockedSources.empty();
  v.hiding = hiding();
  v.choice = choice_;
  v.said = said_;
  v.ask = Ask::Nothing;
  if (locked()) {
    v.ask = Ask::Unlock;
  } else if (const std::optional<Entry>* asked = entry(); asked && *asked) {
    v.ask = std::holds_alternative<AskCurrent>(**asked) ? Ask::Current
            : std::holds_alternative<AskNew>(**asked)   ? Ask::New
            : std::holds_alternative<AskAgain>(**asked) ? Ask::Again
                                                        : Ask::Choose;
  }
  view.appLockWait = waitUntil_ ? static_cast<int>(std::ceil(std::max(0.0, *waitUntil_ - bootSeconds()))) : 0;
}
