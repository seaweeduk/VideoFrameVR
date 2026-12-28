// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "hints.h"

#include "chat_tablet.h"
#include "menu_command.h"
#include "notices.h"
#include "settings.h"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <utility>

namespace {

constexpr const char* kNames[kHints] = {"menu", "volume", "screen", "chat", "seat", "seat_height"};
constexpr double kShown = 5, kFade = 0.2, kQuiet = 10, kHold = 1;

}  // namespace

Hints::Hints(Settings& settings, bool setupForced) : settings_(settings), setupForced_(setupForced) {
  std::istringstream in(settings.hintsLeft);
  for (std::string word; in >> word;)
    for (int i = 0; i < kHints; ++i)
      if (word == kNames[i]) pending_.set(i);
  for (const auto& seat : settings.roomSeat)
    if (!seat.empty()) pending_.reset(static_cast<int>(Hint::Seat));
}

void Hints::store() {
  if (setupForced_) return;
  settings_.hintsLeft.clear();
  for (int i = 0; i < kHints; ++i)
    if (pending_[i]) settings_.hintsLeft += (settings_.hintsLeft.empty() ? "" : " ") + std::string(kNames[i]);
}

void Hints::begin() {
  pending_.set();
  held_ = Hint::Count;
  volumeDue_ = false;
  heightInput_ = HeightInput::None;
  store();
}

bool Hints::handle(const MenuCommand& command) {
  if (command.type != MenuCommand::ToggleShowHints) return false;
  settings_.showHints = !settings_.showHints;
  showing_ = Hint::Count;
  if (settings_.showHints) begin();
  saveSettings(settings_);
  return true;
}

bool Hints::any(bool holdingChat, bool seatPickerOpen) const {
  return settings_.showHints && (showing() || held_ != Hint::Count || pending(Hint::Menu) ||
                                 pending(Hint::Volume) || pending(Hint::Screen) ||
                                 (holdingChat && pending(Hint::Chat)) || (seatPickerOpen && pending(Hint::Seat)) ||
                                 (heightInput_ != HeightInput::None && pending(Hint::SeatHeight)));
}

const ControllerBindings::Twist* Hints::volumeTwist(const ControllerBindings& bindings) {
  const ControllerBindings::Twist* found = nullptr;
  for (const auto& twist : bindings.twists)
    if (twist.value == static_cast<int>(GestureValue::Volume) && !twist.controls.empty() &&
        (!found || twist.controls.front().hand == 1))
      found = &twist;
  return found;
}

Hint Hints::update(const Frame& f, const ControllerBindings& bindings) {
  const auto before = pending_;
  const bool closed = std::exchange(menuWasOpen_, f.menuOpen) && !f.menuOpen;
  if (f.menuPressed) pending_.reset(static_cast<int>(Hint::Menu));
  if (f.volumeTwisted) pending_.reset(static_cast<int>(Hint::Volume));
  if (f.changingSeat) pending_.reset(static_cast<int>(Hint::Seat));
  const bool heightUsed = heightInput_ == HeightInput::Shortcut;
  if (heightUsed) pending_.reset(static_cast<int>(Hint::SeatHeight));
  if (heightUsed || !f.seatPickerOpen) heightInput_ = HeightInput::None;
  if (f.stickUsed != Hint::Count) pending_.reset(static_cast<int>(f.stickUsed));
  if (held_ != f.held) {
    held_ = f.held;
    heldSince_ = f.now;
  }
  const bool ended = showing_ == Hint::Menu         ? f.menuOpen || f.menuPressed
                     : showing_ == Hint::Volume     ? f.menuOpen || f.volumeTwisted
                     : showing_ == Hint::Seat       ? !f.seatPickerOpen || f.changingSeat
                     : showing_ == Hint::SeatHeight ? !f.seatPickerOpen || heightUsed
                                                    : showing_ != held_ || showing_ == f.stickUsed;
  if (!f.allowed || ended || f.now >= shownAt_ + kShown)
    showing_ = Hint::Count;

  Hint start = Hint::Count;
  if (f.allowed && f.now >= nextAt_) {
    if (closed && pending(Hint::Menu)) {
      start = Hint::Menu;
    } else if (closed && volumeDue_ && pending(Hint::Volume) && volumeTwist(bindings)) {
      start = Hint::Volume;
    } else if (held_ != Hint::Count && pending(held_) && f.now - heldSince_ >= kHold) {
      start = held_;
    } else if (f.seatPickerOpen && !f.changingSeat && !f.dragging && f.held == Hint::Count) {
      if (heightInput_ == HeightInput::Slider && pending(Hint::SeatHeight) &&
          !bindings.sources[static_cast<int>(ControlAction::Grab)].empty() &&
          !bindings.sources[static_cast<int>(ControlAction::Stick)].empty())
        start = Hint::SeatHeight;
      else if (pending(Hint::Seat))
        start = Hint::Seat;
    }
  }
  if (start != Hint::Count) {
    showing_ = start;
    shownAt_ = f.now;
    nextAt_ = f.now + kShown + kQuiet;
    pending_.reset(static_cast<int>(start));
    std::printf("Hints: %s shown\n", kNames[static_cast<int>(start)]);
  }
  if (pending_ != before && !setupForced_) {
    store();
    saveSettings(settings_);
  }
  return start;
}

void Hints::addTo(std::vector<OverlayDraw>& overlays, const Texture* texture, int width, int height,
                  Vec3 headPos, Quat headRot, double now, const ChatTablet& chat) const {
  if (!showing() || !texture) return;
  const float in = static_cast<float>((now - shownAt_) / kFade);
  const float out = static_cast<float>((shownAt_ + kShown - now) / kFade);
  using namespace notice_place;
  PanelItem item;
  item.texture = texture;
  if (showing_ == Hint::Chat) {
    const auto held = chat.held();
    if (!held) return;
    const ChatPlace& place = held->place;
    const float scale = kScale * length(transformPoint(place.pose, {}) - headPos) / kNear;
    item.model = place.pose * translation({0, place.height() / 2 + 80 * scale, 0}) *
                 scaling(width * scale, height * scale, 1);
  } else {
    const Mat4 gaze = rotation(headRot);
    item.model = translation(headPos + transformDir(gaze, {0.0f, kLow, -kNear})) * gaze *
                 scaling(width * kScale, height * kScale, 1);
  }
  item.opacity = std::clamp(std::min(in, out), 0.0f, 1.0f);
  overlays.push_back(item);
}
