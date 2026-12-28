// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "offline.h"
#include "settings.h"
#include "user_presence.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

struct MenuCommand;
struct MenuView;
struct OpenRequest;

// The app lock as the menu shows it (Settings' row, the PIN's page).
struct AppLockView {
  // What the PIN's page asks for: nothing (it isn't shown), the PIN that
  // unlocks the app, the current one (to show what is hidden, or for the App
  // lock page), a new one, the new one again. Choose: the App lock page.
  enum class Ask : uint8_t { Nothing, Unlock, Current, New, Again, Choose };
  // Its message line, unless a wait counts down: the last PIN was wrong,
  // the new one typed again didn't match.
  enum class Said : uint8_t { Nothing, Wrong, Mismatch };
  bool pinSet = false;
  bool sources = false;  // it locks chosen sources, not the whole app
  bool hiding = false;   // ... and they are hidden now
  int choice = 0;        // counts the changes to what is chosen
  Ask ask = Ask::Nothing;
  Said said = Said::Nothing;
  bool operator==(const AppLockView& o) const {
    return pinSet == o.pinSet && sources == o.sources && hiding == o.hiding && choice == o.choice &&
           ask == o.ask && said == o.said;
  }
  bool operator!=(const AppLockView& o) const { return !(*this == o); }
};

// The app lock (Settings, App lock): once a PIN of 4 to 8 digits is set,
// the app is locked at every start, after the headset has been off the head
// for a minute, and after a minute in which the app didn't run (the headset
// asleep, perhaps never seen taken off). While locked the menu shows only
// the PIN's page, and commands do nothing but Recenter, open the menu and
// Quit.
//
// With sources chosen (Settings::lockedSources) the app isn't locked: they
// are hidden at every start until the PIN is typed, then shown until the
// app closes or the padlock hides them again. hides() is the one question
// everything that lists, opens or names something asks. Nothing is
// forgotten or disconnected while hidden, and nothing chosen is undone by
// unpinning a folder or signing out of a server. Without the list (lost, or
// an older version that doesn't know it) the PIN locks the whole app.
//
// The PIN is kept in settings.conf as a random salt and the SHA-256 of it
// and the digits, which only keeps the digits from being read off the file.
// Five wrong PINs in a row are free; each one after starts a wait before
// the next try (30 s, 1 min, 5 min, then 15 min). The count is kept in
// settings.conf, and a start with more than five begins that wait again.
// All of it belongs to the PIN: without one there is none.
// Times are the boot clock's (CLOCK_BOOTTIME): it counts on while the
// headset sleeps, and the wall clock can be changed.
class AppLock {
 public:
  static constexpr size_t kMinDigits = 4, kMaxDigits = 8;

  AppLock(Settings& settings, Offline& offline);

  // The whole app is.
  bool locked() const { return std::holds_alternative<Locked>(state_); }
  // The chosen sources are hidden.
  bool hiding() const { return std::holds_alternative<Hiding>(state_); }
  // Whether a location is hidden now: a path, a remote locator, a link, a
  // server's scene or item, a download's source, or a service's id. A file
  // or folder is with the folder, share or computer it is in, and a
  // downloaded copy with what it was copied from too.
  bool hides(std::string_view location) const;
  bool hides(const OpenRequest& request) const;
  bool hides(const Offline::Download& download) const;
  bool hides(const Offline::Drive& drive) const { return hides(drive.root + "/" + Offline::kFolder); }
  // What is chosen, hidden now or not: for the App lock page.
  const std::vector<Settings::LockedSource>& sources() const { return settings_.lockedSources; }
  bool chosen(const std::string& id) const;
  // Another name for a folder or a computer: the path a link leads to, or a
  // computer's name for its root. What is hidden under one is under both.
  void alias(const std::string& location, const std::string& other);
  // Tells Offline which downloads are hidden: also when those change.
  void hideDownloads();
  // Each frame, in poll: whether the headset is worn. True if it has just
  // locked.
  bool update(Presence presence);
  // Its commands, and while locked every other one but Recenter, ToggleMenu
  // and Quit, refused, or while sources are hidden those that name one.
  bool handle(const MenuCommand& c);
  void fill(MenuView& view) const;

 private:
  // What the PIN's page asks for: the current PIN (for the App lock page,
  // else to show what is hidden), the new one, then the new one again; or
  // the App lock page itself, the only one where anything is changed.
  struct AskCurrent {
    bool manage = false;
  };
  struct AskNew {};
  struct AskAgain {
    std::string first;
  };
  struct Choosing {};
  using Entry = std::variant<AskCurrent, AskNew, AskAgain, Choosing>;
  // No PIN; a PIN and everything open (when update() last ran and since when
  // the headset has been off the head, boot seconds); the chosen sources
  // hidden; locked.
  struct Off {
    std::optional<Entry> entry;
  };
  struct Open {
    double lastRun = 0;
    std::optional<double> offSince;
    std::optional<Entry> entry;
  };
  struct Hiding {
    std::optional<Entry> entry;
  };
  struct Locked {};

  const std::optional<Entry>* entry() const;  // none while locked
  std::optional<Entry>* entry();
  bool choosing() const;
  void choose(const std::string& lines, bool lock);
  // Every way to write where something is: its links followed, its computer
  // by name. For a service there is only its id.
  std::vector<std::string> forms(std::string_view location) const;
  void chosenChanged();
  void enter(const std::string& digits);
  bool matches(const std::string& digits) const;
  void right();
  void wrong();
  void startWait();
  bool waiting() const;

  Settings& settings_;
  Offline& offline_;
  std::map<std::string, std::string> aliases_;
  std::vector<std::string> chosen_;  // Settings::lockedSources, in all their forms
  int choice_ = 0;
  std::variant<Off, Open, Hiding, Locked> state_;
  AppLockView::Said said_ = AppLockView::Said::Nothing;
  std::optional<double> waitUntil_;  // boot seconds: no try before then
};
