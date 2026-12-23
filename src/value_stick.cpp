// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "value_stick.h"

#include "hold_boost.h"

#include <algorithm>
#include <cmath>

int ValueStick::update(const ControllerState& input, const Frame& frame) {
  float x = 0.0f;
  bool centred = true;
  for (const HandState& h : input.hands) {
    if (std::abs(h.stickX) > std::abs(h.stickY) && std::abs(h.stickX) > std::abs(x)) x = h.stickX;
    centred = centred && std::abs(h.stickX) < adjust::kStickRelease &&
              std::abs(h.stickY) < adjust::kStickRelease;
  }
  if (!frame.menuOpen || frame.typing || centred) held_ = false;
  if (!held_ && frame.menuOpen && !frame.typing && !frame.seeking &&
      std::abs(x) >= adjust::kStickPress && frame.pointed)
    held_ = true;
  int step = 0;
  if (less_.update(held_ && x <= -adjust::kStickPress, frame.now)) step = -1;
  if (more_.update(held_ && x >= adjust::kStickPress, frame.now)) step = 1;
  const int direction = held_ && std::abs(x) >= adjust::kStickPress ? (x > 0 ? 1 : -1) : 0;
  // Another row, or none, starts it again.
  if (direction == 0 || !frame.pointed)
    push_.reset();
  else if (!push_ || push_->direction != direction || !push_->row.sameRow(*frame.pointed))
    push_ = Push{direction, *frame.pointed, frame.now};
  if (step == 0 || !push_) return step;
  const double most =
      std::max(1.0, std::floor(frame.pointed->steps * adjust::kStickRepeat / adjust::kStickRangeTime));
  const HoldBoost boost{adjust::kStickBoostAfter, adjust::kStickDouble, most};
  return step * static_cast<int>(boost.factor(frame.now - push_->since));
}
