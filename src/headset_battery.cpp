#include "headset_battery.h"

#include "file_util.h"
#include "menu_view.h"
#include "platform.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr double kReadEvery = 60;  // seconds

std::string firstLine(const fs::path& path) {
  std::ifstream in(path);
  std::string line;
  std::getline(in, line);
  return line;
}

// The headset's power supplies, not a device's (a paired gamepad's has the
// scope "Device"): the first battery (empty if there is none), and the
// inputs that say whether a cable is in (`online`: the charger's, the USB
// port's).
struct Supplies {
  fs::path battery;
  std::vector<fs::path> inputs;
};

Supplies findSupplies() {
  Supplies found;
  std::error_code ec;
  for (const fs::directory_entry& supply : fs::directory_iterator("/sys/class/power_supply", ec)) {
    if (firstLine(supply.path() / "scope") == "Device") continue;
    if (firstLine(supply.path() / "type") != "Battery") {
      if (fs::exists(supply.path() / "online", ec)) found.inputs.push_back(supply.path());
    } else if (found.battery.empty()) {
      found.battery = supply.path();
    }
  }
  return found;
}

// On its cable: an input online. The Frame's gauge can't say: its status
// follows the current, "Discharging" on the cable while the charger holds
// it nearly full. With no input to ask, its status, any but unplugged's.
bool onCable(const Supplies& supplies) {
  if (supplies.inputs.empty()) {
    const std::string status = firstLine(supplies.battery / "status");
    return status == "Charging" || status == "Full" || status == "Not charging";
  }
  return std::any_of(supplies.inputs.begin(), supplies.inputs.end(),
                     [](const fs::path& input) { return firstLine(input / "online") == "1"; });
}

HeadsetBattery::Reading readBattery() {
  static const Supplies supplies = findSupplies();
  HeadsetBattery::Reading reading;
  reading.found = !supplies.battery.empty();
  std::ifstream capacity(supplies.battery / "capacity");
  BatteryLevel level;
  if (!reading.found || !(capacity >> level.percent)) return reading;
  level.charging = onCable(supplies);
  reading.level = level;
  return reading;
}

}  // namespace

void HeadsetBattery::update(bool wanted, double now) {
  if (!kStandaloneHeadset || !wanted) return;
  switch (state_) {
    case State::Reading: {
      if (reading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
      const Reading reading = reading_.get();
      if (reading.level) level_ = reading.level;  // a failed read keeps the last; again in a minute
      state_ = reading.found ? State::Read : State::Missing;
      return;
    }
    case State::Read:
      if (now - readAt_ < kReadEvery) return;
      break;
    case State::Unread:
      break;
    case State::Missing:
      return;
  }
  readAt_ = now;
  auto done = std::make_shared<std::promise<Reading>>();
  reading_ = done->get_future();
  queueConfigWork([done] { done->set_value(readBattery()); });
  state_ = State::Reading;
}

void HeadsetBattery::fill(MenuView& view) const { view.battery = level_; }
