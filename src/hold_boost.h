// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <cmath>

// A stick kept pushed one way speeds up, as Magnify's ruler does at its
// ends (value_adjust.h): as it is for the first `after` seconds, then twice
// as fast every `every` seconds, up to `most` times. Its holder counts the
// seconds from the push, and from the start again once it is let go or
// reversed.
struct HoldBoost {
  double after = 0.5, every = 0.5, most = 4;

  // How many times as fast, `held` seconds into the push.
  double factor(double held) const {
    const double past = held - after;
    return past > 0 ? std::min(most, std::pow(2.0, past / every)) : 1.0;
  }
};
