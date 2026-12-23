// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "sound.h"
#include "spatial_scene.h"

struct Reflection {
  Vec3 arrival;
  float seconds;  // after the direct sound: don't move dialogue relative to the picture
  float low, high;
};

struct AcousticSpeaker {
  Vec3 position;
  float diffuse;
  int count;
  static constexpr int kMaxPaths = 8;  // room surfaces and neighbouring seats
  Reflection paths[kMaxPaths];
};

struct AcousticSeat {
  const char* environment;
  const char* id;
  float decay, highDecay, meanFreeTime;
  AcousticSpeaker speakers[kSpatialSpeakers];
};

const AcousticSeat* acousticSeat(Environment environment, const RoomSeat* seat);
SpatialPose spatialPose(const Sound::Listener& listener, const AcousticSeat* seat, int width, int effect);
