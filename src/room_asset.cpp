#include "room_asset.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

// Keep the packed bytes in read-only storage in the executable. No path
// lookup, file access or image decoding on the first frame in a new room.
// Give both symbols external linkage: on ARM64, references through the
// global offset table can otherwise resolve to the same section address.
extern "C" const uint8_t screeningRoom[];
extern "C" const uint32_t screeningRoomSize;
asm(".pushsection .rodata\n"
    ".balign 4\n"
    ".global screeningRoomSize, screeningRoom\n"
    ".hidden screeningRoomSize, screeningRoom\n"
    "screeningRoomSize:\n"
    ".long 1f - screeningRoom\n"
    "screeningRoom:\n"
    ".incbin \"" SCREENING_ROOM_FILE "\"\n"
    "1:\n"
    ".popsection\n");

namespace {

// packaging/rooms/pack.py emits the native vertex and index layouts on both
// targets. Only these built-in assets are read.
struct Header {
  char magic[4];
  uint32_t seats, vertices, indices, width, height;
};

struct Seat {
  char id[32];
  Vec3 eye, target, halfExtent;
  float radius, forwardRadius;
};

static_assert(sizeof(Header) == 24 && sizeof(Seat) == 76 && sizeof(RoomVertex) == 24);

// From behind, the cushion can be half a metre beyond the visible
// chair back. Keep the ring on the same sightline but at the depth of
// the first surface, so stereo and occlusion agree. Intersect the segment
// from the seated eyes, not the moving controller, once at load time.
Vec3 markerCentre(const RoomAsset& room, Vec3 eye, Vec3 target) {
  const Vec3 ray = target - eye;
  float nearest = 1;
  for (size_t i = 0; i < room.indices.size(); i += 3) {
    const Vec3 a = room.vertices[room.indices[i]].position;
    const Vec3 ab = room.vertices[room.indices[i + 1]].position - a;
    const Vec3 ac = room.vertices[room.indices[i + 2]].position - a;
    // Möller-Trumbore, front faces only, barycentrics scaled by det.
    const Vec3 p = cross(ray, ac);
    const float det = dot(ab, p);
    if (det <= 1e-8f) continue;
    const Vec3 offset = eye - a;
    const float u = dot(offset, p);
    if (u < 0 || u > det) continue;
    const Vec3 q = cross(offset, ab);
    const float v = dot(ray, q);
    if (v < 0 || u + v > det) continue;
    const float t = dot(ac, q) / det;
    if (t > 0 && t < nearest) nearest = t;
  }
  return eye + ray * nearest;
}

RoomAsset unpack(const uint8_t* data, size_t size, RoomScreen screen) {
  Header h;
  if (size < sizeof(h)) {
    std::fprintf(stderr, "Incomplete room header (%zu bytes)\n", size);
    return {};
  }
  std::memcpy(&h, data, sizeof(h));
  const size_t vertexBytes = sizeof(RoomVertex) * h.vertices;
  const size_t indexBytes = sizeof(uint32_t) * h.indices;
  const size_t pixels = size_t(h.width) * h.height * 4;
  if (std::memcmp(h.magic, "VRR2", 4) || !h.seats || !h.vertices || !h.indices ||
      !h.width || !h.height || h.width > 4096 || h.height > 4096 ||
      sizeof(h) + h.seats * sizeof(Seat) + vertexBytes + indexBytes + pixels != size) {
    std::fprintf(stderr, "Invalid room (%zu bytes, %u seats, %u vertices, %u indices, %ux%u)\n",
                 size, h.seats, h.vertices, h.indices, h.width, h.height);
    return {};
  }

  RoomAsset room;
  room.screen = screen;
  data += sizeof(h);
  room.seats.reserve(h.seats);
  for (uint32_t i = 0; i < h.seats; ++i) {
    Seat seat;
    std::memcpy(&seat, data, sizeof(seat));
    room.seats.push_back({reinterpret_cast<const char*>(data), seat.eye, seat.target,
                          seat.halfExtent, seat.radius, seat.forwardRadius});
    data += sizeof(seat);
  }
  room.vertices.resize(h.vertices);
  std::memcpy(room.vertices.data(), data, vertexBytes);
  data += vertexBytes;
  room.indices.resize(h.indices);
  std::memcpy(room.indices.data(), data, indexBytes);
  if (h.indices % 3 || *std::max_element(room.indices.begin(), room.indices.end()) >= h.vertices) {
    std::fprintf(stderr, "Invalid room triangles\n");
    return {};
  }
  data += indexBytes;
  room.width = h.width;
  room.height = h.height;
  room.rgba = data;
  for (RoomSeat& from : room.seats) {
    from.markers.reserve(room.seats.size());
    for (const RoomSeat& to : room.seats)
      from.markers.push_back(&from == &to ? to.target : markerCentre(room, from.eye, to.target));
  }
  return room;
}

}  // namespace

const RoomAsset* roomAsset(Environment environment) {
  if (environment != Environment::ScreeningRoom) return nullptr;
  constexpr RoomScreen screen{4.98f, 2.80125f, 5.10f, 0.40f, 0.0f};
  static const RoomAsset room = unpack(screeningRoom, screeningRoomSize, screen);
  return room.seats.empty() ? nullptr : &room;
}

float RoomAsset::clearance(Vec3 eye) const {
  float distance = 0;
  for (const RoomSeat& seat : seats)
    distance = std::max(distance, seat.radius - length(eye - seat.eye));
  return distance;
}

float RoomAsset::clearance(const FloorPose& room, const EyeMatrices& eye) const {
  // The nearest surface is usually the viewer's own backrest. Don't let
  // something entirely behind the eyes force a redraw during a film. Every
  // ray in the view must go forward for this bound, including the corners.
  const Mat4 axes = rotation(room.localToRoom * eye.orientation);
  const float back = std::max(axes.m[2] * eye.tanLeft, axes.m[2] * eye.tanRight) +
                     std::max(axes.m[6] * eye.tanDown, axes.m[6] * eye.tanUp) - axes.m[10];
  const Vec3 position = room.pointInRoom(eye.position);
  if (back >= 0) return clearance(position);
  float distance = 0;
  for (const RoomSeat& seat : seats) {
    const Vec3 offset = position - seat.eye;
    const float radius = offset.z <= 0.15f ? seat.forwardRadius : seat.radius;
    distance = std::max(distance, radius - length(offset));
  }
  return distance;
}
