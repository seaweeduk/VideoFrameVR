// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "theatre_look.h"

#include <algorithm>

namespace {

// How long the turn takes each way, from wherever it is.
constexpr double kEnterSeconds = 3.0, kLeaveSeconds = 1.5;

}  // namespace

void TheatreLook::start(Phase phase, double now) {
  phase_ = phase;
  startedAt_ = now;
  fromBrightness_ = brightness_;
  fromShare_ = share_;
}

void TheatreLook::update(bool wanted, double now) {
  switch (phase_) {
    case Phase::Off:
    case Phase::Leaving:
      if (wanted) start(Phase::Entering, now);
      break;
    case Phase::Entering:
    case Phase::On:
      if (!wanted) start(Phase::Leaving, now);
      break;
  }
  if (phase_ == Phase::Off || phase_ == Phase::On) return;
  const bool entering = phase_ == Phase::Entering;
  const double f = std::clamp((now - startedAt_) / (entering ? kEnterSeconds : kLeaveSeconds), 0.0, 1.0);
  // The brightness eases out, f + f²(1 − f); the share moves evenly, eased
  // only where it is read (content()).
  const float done = static_cast<float>(f);
  const float eased = done + done * done * (1.0f - done);
  const float toBrightness = entering ? 0.0f : 1.0f, toShare = entering ? 1.0f : 0.0f;
  brightness_ = fromBrightness_ + (toBrightness - fromBrightness_) * eased;
  share_ = fromShare_ + (toShare - fromShare_) * done;
  if (f >= 1.0) phase_ = entering ? Phase::On : Phase::Off;
}

void TheatreLook::reset() {
  phase_ = Phase::Off;
  brightness_ = 1.0f;
  share_ = 0.0f;
}

float TheatreLook::content() const {
  const float c = std::clamp(share_, 0.0f, 1.0f);
  return c * c * (3.0f - 2.0f * c);
}
