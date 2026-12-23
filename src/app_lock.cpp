// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "app_lock.h"

#include "menu_command.h"
#include "menu_view.h"
#include "settings.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <random>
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

}  // namespace

AppLock::AppLock(Settings& settings) : settings_(settings) {
  if (settings_.appLockPin.empty()) {
    settings_.appLockWrongTries = 0;  // left by a PIN deleted from settings.conf
  } else {
    state_ = Locked{};
    startWait();
  }
}

const std::optional<AppLock::Entry>* AppLock::entry() const {
  if (const Off* off = std::get_if<Off>(&state_)) return &off->entry;
  if (const Open* open = std::get_if<Open>(&state_)) return &open->entry;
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
    case MenuCommand::ChangePin:
    case MenuCommand::RemovePin:
      if (std::holds_alternative<Open>(state_)) *asked = AskCurrent{c.type == MenuCommand::RemovePin};
      break;
    case MenuCommand::CancelPin:
      if (asked) asked->reset();
      break;
    case MenuCommand::EnterPin: enter(c.path); break;
    default:
      if (!locked() || c.type == MenuCommand::None || c.type == MenuCommand::Recenter ||
          c.type == MenuCommand::ToggleMenu || c.type == MenuCommand::Quit)
        return false;
      std::printf("App lock: %s refused while locked\n", commandName(c.type));
      return true;
  }
  if (c.type != MenuCommand::EnterPin) said_ = AppLockView::Said::Nothing;
  return true;
}

void AppLock::enter(const std::string& digits) {
  std::optional<Entry>* asked = entry();
  if (!validPin(digits) || waiting() || (!locked() && !(asked && *asked))) return;
  said_ = AppLockView::Said::Nothing;
  if (locked() || std::holds_alternative<AskCurrent>(**asked)) {
    if (!matches(digits)) return wrong();
    right();
    if (locked()) {
      std::printf("App lock: unlocked\n");
      state_ = Open{bootSeconds()};
    } else if (std::get<AskCurrent>(**asked).remove) {
      std::printf("App lock: PIN removed\n");
      settings_.appLockPin.clear();
      saveSettings(settings_);
      state_ = Off{};
    } else {
      *asked = AskNew{};
    }
  } else if (std::holds_alternative<AskNew>(**asked)) {
    *asked = AskAgain{digits};
  } else if (std::get<AskAgain>(**asked).first != digits) {
    said_ = AppLockView::Said::Mismatch;
    *asked = AskNew{};
  } else {
    std::printf("App lock: PIN set\n");
    settings_.appLockPin = hashed(digits);
    saveSettings(settings_);
    state_ = Open{bootSeconds()};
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
  v.said = said_;
  v.ask = Ask::Nothing;
  if (locked()) {
    v.ask = Ask::Unlock;
  } else if (const std::optional<Entry>* asked = entry(); asked && *asked) {
    v.ask = std::holds_alternative<AskCurrent>(**asked) ? Ask::Current
            : std::holds_alternative<AskNew>(**asked)   ? Ask::New
                                                        : Ask::Again;
  }
  view.appLockWait = waitUntil_ ? static_cast<int>(std::ceil(std::max(0.0, *waitUntil_ - bootSeconds()))) : 0;
}
