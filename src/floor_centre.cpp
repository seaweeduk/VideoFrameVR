// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "floor_centre.h"

void FloorCentre::update(unsigned runtimeMoves) {
  if (runtimeMoves == runtimeMoves_) return;
  runtimeMoves_ = runtimeMoves;
  state_ = State::FollowingRuntime;
}

void FloorCentre::recentred(Vec3 headPosition, float headingYaw) {
  centre_.origin = headPosition;
  centre_.setHeading(headingYaw);
  state_ = State::CentredByApp;
}

FloorPose FloorCentre::pose(const FloorPose& runtime) const {
  if (state_ == State::FollowingRuntime) return runtime;
  FloorPose centred = runtime;
  centred.origin.x = centre_.origin.x;
  centred.origin.z = centre_.origin.z;
  centred.localToRoom = centre_.localToRoom;
  return centred;
}
