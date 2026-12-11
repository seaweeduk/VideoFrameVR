#pragma once

#include "environment.h"
#include "eye_state.h"

#include <cstdint>
#include <vector>

// Metres, +Y up, looking down -Z. The first seat's eyes are at the origin.
struct RoomSeat {
  const char* id;
  Vec3 eye;
  Vec3 target, halfExtent;  // selectable part of the chair
  float radius;             // empty sphere about the eyes, for frame reuse
  float forwardRadius;      // when the headrest is out of view
};

struct RoomVertex {
  Vec3 position;
  float u, v;
  uint8_t weights[4];  // house lights, left and right screen spill, padding
};

struct RoomAsset {
  std::vector<RoomSeat> seats;
  std::vector<RoomVertex> vertices;
  std::vector<uint32_t> indices;
  uint32_t width, height;
  const uint8_t* rgba;  // baked sRGB, linear screen response in alpha, in the packed file

  // A lower bound on the distance to any surface, including behind the head.
  float clearance(Vec3 eyeInRoom) const;
  float clearance(const FloorPose& room, const EyeMatrices& eye) const;
};

// Immutable, built in. Null for environments without a mesh.
const RoomAsset* roomAsset(Environment environment);
