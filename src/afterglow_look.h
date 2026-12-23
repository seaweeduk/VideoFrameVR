// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Afterglow's room going dark while a picture is open on the flat screen,
// and coming back when it closes (afterglow.h): the room's own light goes
// from where it is to exactly 0 over 2.5 s and back to 1 over 1.5 s, eased
// at both ends. The picture's own light is PictureGlow's, which knows when
// the first picture arrives.
class AfterglowLook {
 public:
  // Each frame; `picture`: a picture is open on the flat screen. `now`:
  // seconds.
  void update(bool picture, double now);
  // Straight to the room with nothing open (Afterglow not shown).
  void reset();

  float room() const { return room_; }  // 1 with nothing open, 0 with a picture

 private:
  // Nothing open; going dark for a picture; dark; coming back.
  enum class Phase { Lit, Dimming, Dim, Brightening };
  void start(Phase phase, double now);

  Phase phase_ = Phase::Lit;
  double startedAt_ = 0;
  // Where the room's change started, and where it is.
  float fromRoom_ = 1, room_ = 1;
};
