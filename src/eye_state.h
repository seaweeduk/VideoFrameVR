// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

struct EyeMatrices {
  Mat4 projection;
  Mat4 view;
  // The same view as raw orientation + field-of-view tangents, for shaders
  // that compute a view ray per pixel.
  Quat orientation;
  Vec3 position;
  float tanLeft = 0, tanRight = 0, tanUp = 0, tanDown = 0;
};

// The room's floor in local space (XrContext::floor()): the runtime's
// standing origin and its heading about up, or a guess 1.6 m below the
// local origin where the runtime has none.
struct FloorPose {
  Vec3 origin{0.0f, -1.6f, 0.0f};
  Quat localToRoom;  // inverse of the floor's heading, set only when the floor moves

  void setHeading(float yaw) {
    localToRoom = {0, std::sin(-0.5f * yaw), 0, std::cos(-0.5f * yaw)};
  }
  Vec3 directionInRoom(Vec3 v) const {
    const float s = 2 * localToRoom.y * localToRoom.w;
    const float c = 1 - 2 * localToRoom.y * localToRoom.y;
    return {c * v.x + s * v.z, v.y, c * v.z - s * v.x};
  }
  Vec3 pointInRoom(Vec3 p) const { return directionInRoom(p - origin); }
};

// Eye gaze from XR_EXT_eye_gaze_interaction (Steam Frame), updated by the
// beginFrame()s that are asked for it (XrInput::followGaze()).
struct GazeState {
  bool available = false;  // the runtime offers it and the system supports it
  bool active = true;      // when last asked, the input was delivering (permission, tracker on)
  bool valid = false;      // a pose this frame
  bool tracked = false;    // ... measured, not estimated
  Vec3 origin;             // local space
  Quat orientation;        // the gaze looks along -Z of this orientation
  bool ageKnown = false;
  double ageSeconds = 0;   // sample time before the frame's display time (negative: predicted)
  double sampleSeconds = 0;  // the sample time itself (XrTime in seconds)
};
