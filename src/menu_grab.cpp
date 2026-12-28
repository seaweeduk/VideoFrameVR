// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_grab.h"

#include "vr_space.h"

void MenuGrab::update(const ControllerState& input, const Frame& frame, MenuPanels& panel) {
  // Grip on the menu: it follows the hand and keeps facing the viewer.
  if (hand_ && !input.hands[*hand_].grip) hand_.reset();
  for (int h = 0; h < 2 && !hand_ && !frame.screenHeld && frame.headValid; ++h) {
    const HandState& g = input.hands[h];
    if (!g.gripPressed || !frame.onMenu[h]) continue;
    hand_ = h;
    startPoint_ = panel.front();
    startInverse_ = poseInverse(g.aimPosition, g.aimOrientation);
    buzz(h, 0.25f, 0.012);
  }
  if (hand_ && input.hands[*hand_].poseValid && frame.headValid) {
    const HandState& g = input.hands[*hand_];
    const Vec3 point =
        transformPoint(poseMatrix(g.aimPosition, g.aimOrientation) * startInverse_, startPoint_);
    panel.moveFront(point, frame.headPos,
                    frame.tilt ? transformDir(panel.orientation, {0.0f, 1.0f, 0.0f})
                               : uprightFor(point - frame.headPos, frame.headUp));
  }
}
