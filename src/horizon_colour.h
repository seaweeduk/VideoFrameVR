// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "image_readback.h"
#include "room_colour.h"

#include <cstdint>

// The colours Afterglow's horizon takes from the picture while one is open
// (afterglow.h), picked as SteamVR picks its room's (RoomColour): the
// picture's top left and top right quarters' for the horizon left and
// right of the screen. The picks are made a little more colourful, since
// dim light looks greyer than it is, and brought nearer one brightness,
// since a yellow at half lightness is many times a blue's light. They
// follow the picture as fast as SteamVR's do, a little smoothed, so a cut
// is a change over about a second, never a flash. How bright they are
// follows the whole picture's light more slowly, and stays above a floor: a
// dark scene has a darker horizon, a black one still has one. A picture
// without colour gives none: the horizon keeps what it had, or the look's
// own.
class HorizonColour {
 public:
  // The capture's side in texels (PictureGlow's readback).
  static constexpr int kSize = 128;

  // A new copy of the picture's capture: kSize x kSize RGBA8 texels.
  void analyse(const ImageReadback::Pixels& capture);
  // Eases the colours toward the picks, to `now` (seconds). `shownSince`:
  // when the picture first showed.
  void step(double now, double shownSince);
  // No picture: forgotten.
  void reset();

  // How much of the picture's colours shows: 0 before the first picks,
  // coming in to 1 from them, or from when the picture first showed if it
  // had colours all along.
  float shown() const { return shown_; }
  // The horizon's colour left (0) and right (1) of the screen, linear RGB,
  // to be shown at level().
  const float* core(int side) const { return colours_[side]; }
  float level() const { return level_; }

 private:
  // No picks yet; showing them.
  enum class Phase { None, Shown };

  RoomColour sides_;  // its top quarters are the picks
  Phase phase_ = Phase::None;
  double since_ = 0, at_ = 0;  // when the colours start to come in, and the last step
  float colours_[2][3] = {};  // the horizon's left and right
  float light_ = -1;  // the last capture's mean light, linear; none yet: below 0
  float level_ = 0, shown_ = 0;
};
