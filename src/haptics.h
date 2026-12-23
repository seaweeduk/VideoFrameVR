// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_feel.h"
#include "xr_input.h"

// A short pulse on a controller (0 left, 1 right, -1 both), on events
// only, unless Settings has Controller vibration off. Pulses asked for in
// one frame go out together at its end (send()), the strongest per hand: a
// later request would cut an earlier one short.
class Haptics {
 public:
  void pulse(int hand, float amplitude, double seconds, float frequency = 0) {
    for (int h = 0; h < 2; ++h)
      if ((hand < 0 || hand == h) && amplitude > pulses_[h].amplitude)
        pulses_[h] = {amplitude, seconds, frequency};
  }

  // What the menu felt (Menu::takeFeel()), a single impulse on `hand`.
  void feel(Feel feel, int hand) {
    switch (feel) {
      case Feel::Tick: pulse(hand, 0.08f, 0, 1); break;
      case Feel::Enter: pulse(hand, 0.16f, 0, 1); break;
      case Feel::Detent: pulse(hand, 0.2f, 0, 1); break;
      case Feel::Edge: pulse(hand, 1.0f, 0, 1); break;
      case Feel::None: break;
    }
  }

  // Once a frame, after everything that pulses: sends this frame's pulses
  // and forgets them.
  void send(XrInput& input, bool vibration) {
    for (int h = 0; h < 2; ++h) {
      if (pulses_[h].amplitude > 0 && vibration)
        input.vibrate(h, pulses_[h].amplitude, pulses_[h].seconds, pulses_[h].frequency);
      pulses_[h] = {};
    }
  }

 private:
  struct Pulse {
    float amplitude = 0;
    double seconds = 0;
    float frequency = 0;
  } pulses_[2];
};
