#pragma once

#include "environment.h"
#include "eye_state.h"

#include <cstdint>
#include <vector>

// Metres, +Y up, looking down -Z. The first seat's eyes are at the origin.
struct RoomSeat {
  const char* id;
  Vec3 eye;
  Vec3 target;                // ring centre just above the cushion
  Vec3 halfExtent;            // selection ellipsoid radii along the room axes
  float radius;               // empty sphere about the eyes, for frame reuse
  float forwardRadius;        // when the headrest is out of view
  std::vector<Vec3> markers;  // ring centres as seen from here, in seat order
};

struct RoomVertex {
  Vec3 position;
  float u, v;
  uint8_t weights[4];  // house, left and right spill, rounded edge (0: matte)
};

// Centred on the room's -Z axis. Metres from the first seat's eyes,
// with the same bend as ScreenSize (0 flat, 1 around the seat).
struct RoomScreen {
  float width, height, distance, elevation, curve;
};

struct RoomAsset {
  RoomScreen screen;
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
