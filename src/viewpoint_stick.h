// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_state.h"
#include "value_adjust.h"
#include "viewpoint.h"
#include "vr_input.h"

#include <optional>

// In a cinema, grip and up/down adjust seated eye height in steps.
// In 180°/360° video, up or down moves the viewpoint toward or
// away from the picture; with one grip held (either hand's, as the flat
// screen's height), up or down its height and left or right sideways. With a
// grip held the push is deliberate, so it moves the viewpoint at once, and a
// tap moves it a little; toward or away, without a grip, the stick moves it
// only once held a moment in one direction, so that a thumb brushing past
// doesn't move the picture. A push sideways is a seek's or the viewpoint's
// from when it starts until the stick is back in the middle, whatever the
// grip does meanwhile; after a seek's, the stick doesn't move the viewpoint,
// so that a thumb sweeping round to seek doesn't move the picture.
class ViewpointStick {
 public:
  static constexpr double kHoldSeconds = 0.35;  // toward or away, before it moves
  static constexpr float kRadiiPerSecond = 0.05f;  // how fast it then moves

  // What else is going on this frame.
  struct Frame {
    double now = 0;
    float dt = 0;
    bool surround = false;    // a 180°/360° video's picture shows
    bool seated = false;      // a visible cinema seat can be adjusted
    bool sticksFree = false;  // no list, menu value or keyboard takes them
    bool menuHeld = false;    // a grip holds the menu
    bool onMenu[2] = {};      // the hand points at the menu: its stick isn't the viewpoint's
  };
  // How far the sticks move it this frame, in radii along each axis.
  struct Moves {
    float by[kViewAxes] = {};
    int heightSteps = 0;
  };

  // Each frame, before the seek.
  Moves update(const ControllerState& input, const Frame& frame);
  // The hand's stick sideways is the viewpoint's: it doesn't seek.
  bool takesSideways(int hand) const { return hands_[hand].sideways == Sideways::Viewpoint; }

 private:
  // Whose the stick's push sideways is: none yet (back in the middle), a
  // seek's or the viewpoint's.
  enum class Sideways { Free, Seek, Viewpoint };
  // Which way a stick is held: along which axis, and which way along it.
  struct Push {
    ViewAxis axis = ViewAxis::Count;
    int sign = 0;
    bool operator==(const Push& o) const { return axis == o.axis && sign == o.sign; }
  };
  struct Hand {
    Sideways sideways = Sideways::Free;
    Push push;
    std::optional<double> since;  // held that way from then
  };
  Hand hands_[2];
  HoldRepeat lower_{adjust::kStickDelay, adjust::kStickRepeat};
  HoldRepeat raise_{adjust::kStickDelay, adjust::kStickRepeat};
};
