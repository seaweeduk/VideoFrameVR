#pragma once

#include "environment.h"
#include "eye_state.h"

#include <cstdint>
#include <vector>

// Metres, +Y up, looking down -Z. The first seat is centred at X = 0.
struct RoomSeat {
  const char* id;
  Vec3 eye;                   // 75 cm above the cushion at the hips
  Vec3 target;                // ring centre just above the cushion
  Vec3 halfExtent;            // selection ellipsoid radii along the room axes
  float radius;               // empty sphere about the eyes, for frame reuse
  float forwardRadius;        // when the headrest is out of view
  std::vector<Vec3> markers;  // ring centres as seen from here, in seat order
  float screenRadius = 0;     // when the viewer's own chair is below the view
};

struct RoomVertex {
  Vec3 position;
  uint16_t uv[2];
  uint8_t weights[4];  // house, accents, total spill, rounded edge (0: matte)
  uint8_t zones[2][4];  // share of spill from each screen region, top row first
  uint8_t tint[4];  // diffuse RGB and strength of the moving highlight
};

// Centred on the room's -Z axis. Metres from the room origin,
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

  // Large rooms put the outer and rear seats first. Skip an invisible
  // prefix of the index buffer, still drawing the room in one call.
  struct Bounds {
    Vec3 low, high;
  };
  std::vector<Bounds> batches;
  uint32_t firstIndex(const Mat4& clipFromRoom) const;

  // A lower bound on the distance to any surface, including behind the head.
  float clearance(Vec3 eyeInRoom) const;
  float clearance(const FloorPose& room, const EyeMatrices& eye) const;
};

// Immutable, built in. Null for environments without a mesh.
const RoomAsset* roomAsset(Environment environment);
