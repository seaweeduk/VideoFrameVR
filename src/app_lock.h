// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "user_presence.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

struct MenuCommand;
struct MenuView;
struct Settings;

// The app lock as the menu shows it (Settings' row, the PIN's page).
struct AppLockView {
  // What the PIN's page asks for: nothing (it isn't shown), the PIN that
  // unlocks the app, the current one (to change or remove it), a new one,
  // the new one again.
  enum class Ask : uint8_t { Nothing, Unlock, Current, New, Again };
  // Its message line, unless a wait counts down: the last PIN was wrong,
  // the new one typed again didn't match.
  enum class Said : uint8_t { Nothing, Wrong, Mismatch };
  bool pinSet = false;
  Ask ask = Ask::Nothing;
  Said said = Said::Nothing;
  bool operator==(const AppLockView& o) const { return pinSet == o.pinSet && ask == o.ask && said == o.said; }
  bool operator!=(const AppLockView& o) const { return !(*this == o); }
};

// The app lock (Settings, App lock): once a PIN of 4 to 8 digits is set,
// the app is locked at every start, after the headset has been off the head
// for a minute, and after a minute in which the app didn't run (the headset
// asleep, perhaps never seen taken off). While locked the menu shows only
// the PIN's page, and commands do nothing but Recenter, open the menu and
// Quit.
//
// The PIN is kept in settings.conf as a random salt and the SHA-256 of it
// and the digits, which only keeps the digits from being read off the file.
// Five wrong PINs in a row are free; each one after starts a wait before
// the next try (30 s, 1 min, 5 min, then 15 min). The count is kept in
// settings.conf, and a start with more than five begins that wait again.
// Both belong to the PIN: without one there is neither.
// Times are the boot clock's (CLOCK_BOOTTIME): it counts on while the
// headset sleeps, and the wall clock can be changed.
class AppLock {
 public:
  static constexpr size_t kMinDigits = 4, kMaxDigits = 8;

  explicit AppLock(Settings& settings);

  bool locked() const { return std::holds_alternative<Locked>(state_); }
  // Each frame, in poll: whether the headset is worn. True if it has just
  // locked.
  bool update(Presence presence);
  // Its commands (SetPin, ChangePin, RemovePin, EnterPin, CancelPin), and
  // while locked every other one but Recenter, ToggleMenu and Quit, refused.
  bool handle(const MenuCommand& c);
  void fill(MenuView& view) const;

 private:
  // Settings' Set, Change or Remove: the PIN's page asks for the current
  // PIN (to remove it, or change it), the new one, then the new one again.
  struct AskCurrent {
    bool remove = false;
  };
  struct AskNew {};
  struct AskAgain {
    std::string first;
  };
  using Entry = std::variant<AskCurrent, AskNew, AskAgain>;
  // No PIN; a PIN and the app open (when update() last ran and since when
  // the headset has been off the head, boot seconds); locked. Settings'
  // steps only while it isn't locked.
  struct Off {
    std::optional<Entry> entry;
  };
  struct Open {
    double lastRun = 0;
    std::optional<double> offSince;
    std::optional<Entry> entry;
  };
  struct Locked {};

  const std::optional<Entry>* entry() const;  // none while locked
  std::optional<Entry>* entry();
  void enter(const std::string& digits);
  bool matches(const std::string& digits) const;
  void right();
  void wrong();
  void startWait();
  bool waiting() const;

  Settings& settings_;
  std::variant<Off, Open, Locked> state_;
  AppLockView::Said said_ = AppLockView::Said::Nothing;
  std::optional<double> waitUntil_;  // boot seconds: no try before then
};
