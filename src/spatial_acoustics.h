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
  int count;
  static constexpr int kMaxPaths = 24;  // six first-order and eighteen second-order images
  Reflection paths[kMaxPaths];
};

struct AcousticSeat {
  const char* environment;
  const char* id;
  float decay, damping;
  AcousticSpeaker speakers[kSpatialSpeakers];
};

const AcousticSeat* acousticSeat(Environment environment, const RoomSeat* seat);
SpatialPose spatialPose(const Sound::Listener& listener, const AcousticSeat* seat, int width, int effect);
