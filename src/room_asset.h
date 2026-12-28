// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "environment.h"
#include "eye_state.h"

#include <cstddef>
#include <cstdint>
#include <vector>

// JPEG previews in menu order. Reading them never unpacks a room.
struct EnvironmentCard {
  Environment environment;
  const uint8_t* jpeg;
  uint32_t size;
};
extern const EnvironmentCard kEnvironmentCards[];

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
  uint8_t weights[4];  // house, accents, total spill, finish (0 matte, 1-254 rounded, 255 planar)
  uint8_t zones[2][4];  // share of spill from each screen region, top row first
  uint8_t tint[4];  // diffuse RGB and highlight strength (planar: X bit, 2 finish bits, 5 sqrt strength bits)
  // Hollywood Hills and Snow Lodge have shaders and a layout of their own.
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

  // Hollywood Hills and Snow Lodge, in drawing order.
  struct Part {
    uint32_t first, end;
    enum Kind { kSnow, kSolid, kNight } kind;
    bool distant;  // travels with the eye
  };
  std::vector<Part> parts;

  // Baked sRGB, linear screen response in alpha. BC7 blocks in the packed
  // file, each smaller copy after the larger one.
  struct Level {
    uint32_t width, height;
    size_t offset;
  };
  std::vector<Level> levels;
  const uint8_t* atlas;
  size_t atlasBytes;

  // Boxes around runs of triangles, in index order.
  struct Bounds {
    Vec3 low, high;
  };
  std::vector<Bounds> batches;
  // The next run of indices from `at` that may be in view, up to `end`.
  // Empty once there are none.
  struct Run {
    uint32_t first, count;
  };
  Run visibleRun(const Mat4& clipFromRoom, uint32_t at, uint32_t end) const;

  // A lower bound on the distance to any surface, including behind the head.
  float clearance(Vec3 eyeInRoom) const;
  float clearance(const FloorPose& room, const EyeMatrices& eye) const;
};

// Every mesh has at least one eye point. Null for environments without a mesh.
const RoomAsset* roomAsset(Environment environment);

// One eye's bound on parallax in the visible part of the room. Shared by
// nearby views, never tied to the seat or its nominal eye height.
class RoomClearance {
 public:
  // Eye travel divided by this bounds the angular shift in radians.
  // Non-positive until we have a bound covering both views.
  float parallaxDistance(const RoomAsset& room, const FloorPose& floor, const EyeMatrices& eye,
                         const EyeMatrices& drawn);

 private:
  void start(const RoomAsset& room, Vec3 origin, const Mat4& axes, const EyeMatrices& eye);
  bool covers(Vec3 position, const Mat4& axes, const EyeMatrices& eye) const;
  void consider(std::size_t first);
  void advance();
  float along(Vec3 movement) const;

  const RoomAsset* room_ = nullptr;
  Vec3 centre_;
  Vec3 sides_[4];
  uint32_t next_ = 0;
  float nearestSquared_ = 0;
  float searchSquared_ = 0;
  Vec3 axial_;
};
