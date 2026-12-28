// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

// Steadies a hand's aim, for the pointer and for what the hand holds: a One
// Euro filter on its orientation and one on its position, so tracking noise
// doesn't shake the dot on a panel 1.5 m away while a quick sweep still
// follows the hand. Cutoff (MenuFeel): pointMinCutoff at rest, plus pointBeta
// per rad/s or m/s of the filtered speed, that speed itself filtered at
// pointSpeedCutoff. A minimum cutoff of 0 turns it off.
class PointerFilter {
 public:
  struct Aim {
    Vec3 position;
    Quat orientation;
  };
  // The raw aim at `seconds`: the steadied one.
  Aim update(const Aim& aim, double seconds);
  // Tracking was lost: the next aim is taken as it is.
  void reset() { at_ = -1; }

 private:
  Aim steady_;
  Vec3 moving_, turning_;  // filtered rates of change, per second
  double at_ = -1;         // time of the last aim, -1 none
};
