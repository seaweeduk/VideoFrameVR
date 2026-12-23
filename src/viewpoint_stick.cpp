// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "viewpoint_stick.h"

#include <algorithm>
#include <cmath>

ViewpointStick::Moves ViewpointStick::update(const ControllerState& input, const Frame& frame) {
  const int grips = input.hands[0].grip + input.hands[1].grip;
  const bool gripped = grips == 1;
  const bool sticksFree = frame.sticksFree && !frame.menuHeld && grips < 2;
  int height = 0;
  Moves out;
  for (int h = 0; h < 2; ++h) {
    const HandState& g = input.hands[h];
    Hand& hand = hands_[h];
    const bool free = sticksFree && !frame.onMenu[h];
    const bool moves = frame.surround && free;
    const float x = std::abs(g.stickX), y = std::abs(g.stickY);
    if (x < 0.3f && y < 0.3f)
      hand.sideways = Sideways::Free;
    else if (hand.sideways == Sideways::Free && x > y && x > 0.5f)
      hand.sideways = gripped && moves ? Sideways::Viewpoint : Sideways::Seek;
    // Held whether or not it may move the viewpoint now (the menu, a list),
    // so that it moves at once when it may.
    Push push;
    if (hand.sideways != Sideways::Seek && std::max(x, y) > 0.75f) {
      if (y > x)
        push = {gripped ? ViewAxis::Up : ViewAxis::Forward, g.stickY > 0 ? 1 : -1};
      else if (gripped && hand.sideways == Sideways::Viewpoint)
        push = {ViewAxis::Right, g.stickX > 0 ? 1 : -1};
    }
    if (frame.seated && free && push.axis == ViewAxis::Up) {
      height += push.sign;
      // Don't seek if the thumb rolls sideways on the way back to centre.
      hand.sideways = Sideways::Viewpoint;
    }
    if (push.axis == ViewAxis::Count) {
      hand.since.reset();
    } else if (!hand.since || !(push == hand.push)) {
      hand.since = frame.now;
    }
    hand.push = push;
    const double wait = push.axis == ViewAxis::Forward ? kHoldSeconds : 0;
    if (moves && hand.since && frame.now - *hand.since >= wait)
      out.by[static_cast<int>(push.axis)] += push.sign * kRadiiPerSecond * frame.dt;
  }
  if (lower_.update(height < 0, frame.now)) out.heightSteps = -1;
  if (raise_.update(height > 0, frame.now)) out.heightSteps = 1;
  return out;
}
