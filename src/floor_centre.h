// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_state.h"
#include "xmath.h"

// Where the floor of SteamVR's look is centred and which way it faces. It
// follows the runtime's standing space (XrContext::floor()), as SteamVR's
// own floor does, until the app's Recenter puts its centre under the head,
// turned to the heading the screen takes, as SteamVR's own recentre moves
// the play area. The runtime moving its spaces afterwards (its own recentre)
// is newer, and the floor follows it again. The height is always the
// runtime's.
class FloorCentre {
 public:
  // Each frame, before recentred(): how often the runtime's floor has been
  // located again after its spaces moved (XrContext::floorMoves()).
  void update(unsigned runtimeMoves);
  // The app's Recenter: the head's position in local space and its heading
  // (yawFromQuat(), the screen's turn from headFrame()).
  void recentred(Vec3 headPosition, float headingYaw);
  // The floor to draw, given the runtime's.
  FloorPose pose(const FloorPose& runtime) const;

 private:
  enum class State { FollowingRuntime, CentredByApp };
  State state_ = State::FollowingRuntime;
  unsigned runtimeMoves_ = 0;
  // CentredByApp: the head's place (y unused) and heading at the Recenter.
  FloorPose centre_;
};
