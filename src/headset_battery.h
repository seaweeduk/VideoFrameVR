#pragma once

#include <future>
#include <optional>

struct MenuView;

// The headset's battery: its charge in percent, and whether it is on its
// cable (charging, full or held there: the bolt).
struct BatteryLevel {
  int percent = 0;
  bool charging = false;
  bool operator==(const BatteryLevel& o) const { return percent == o.percent && charging == o.charging; }
  bool operator!=(const BatteryLevel& o) const { return !(*this == o); }
};

// The Frame's battery, shown before the strip's Quit (Settings::headsetBattery).
// Read on the config queue (queueConfigWork: a fuel gauge's read can reach the
// hardware), only while the menu is open and the battery is shown, at most
// once a minute. Elsewhere it reads nothing.
class HeadsetBattery {
 public:
  // Each frame: `wanted` while the menu is open and the battery shown; seconds.
  void update(bool wanted, double now);
  void fill(MenuView& view) const;

  // A read's result: whether there is a battery, and its level unless the
  // read failed.
  struct Reading {
    bool found = false;
    std::optional<BatteryLevel> level;
  };

 private:
  // Not read yet, a reading on the queue, read (the next a minute after the
  // last), or no battery found: not read again.
  enum class State { Unread, Reading, Read, Missing };
  State state_ = State::Unread;
  std::future<Reading> reading_;  // Reading's
  std::optional<BatteryLevel> level_;  // the last good reading
  double readAt_ = 0;  // seconds: the last reading asked for
};
