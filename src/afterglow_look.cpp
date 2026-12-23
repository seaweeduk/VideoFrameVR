// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "afterglow_look.h"

#include <algorithm>

namespace {

// How long the room takes each way.
constexpr double kRoomOut = 2.5, kRoomIn = 1.5;

// How far a change of `seconds` has got after `elapsed`, eased in and out.
float eased(double elapsed, double seconds) {
  const float f = static_cast<float>(std::clamp(elapsed / seconds, 0.0, 1.0));
  return f * f * (3.0f - 2.0f * f);
}

}  // namespace

void AfterglowLook::start(Phase phase, double now) {
  phase_ = phase;
  startedAt_ = now;
  fromRoom_ = room_;
}

void AfterglowLook::update(bool picture, double now) {
  switch (phase_) {
    case Phase::Lit:
    case Phase::Brightening:
      if (picture) start(Phase::Dimming, now);
      break;
    case Phase::Dimming:
    case Phase::Dim:
      if (!picture) start(Phase::Brightening, now);
      break;
  }
  if (phase_ == Phase::Lit || phase_ == Phase::Dim) return;
  const double elapsed = now - startedAt_;
  if (phase_ == Phase::Dimming) {
    room_ = fromRoom_ * (1.0f - eased(elapsed, kRoomOut));
    if (elapsed >= kRoomOut) phase_ = Phase::Dim;
  } else {
    room_ = fromRoom_ + (1.0f - fromRoom_) * eased(elapsed, kRoomIn);
    if (elapsed >= kRoomIn) phase_ = Phase::Lit;
  }
}

void AfterglowLook::reset() {
  phase_ = Phase::Lit;
  room_ = 1.0f;
}
