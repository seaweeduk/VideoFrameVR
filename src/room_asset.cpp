#include "room_asset.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

// Keep the packed bytes in read-only storage in the executable. No path
// lookup, file access or image decoding on the first frame in a new room.
// Give both symbols external linkage: on ARM64, references through the
// global offset table can otherwise resolve to the same section address.
#define EMBED_ROOM(name, file)                      \
  extern "C" const uint8_t name[];                  \
  extern "C" const uint32_t name##Size;             \
  asm(".pushsection .rodata\n"                      \
      ".balign 4\n"                                 \
      ".global " #name "Size, " #name "\n"          \
      ".hidden " #name "Size, " #name "\n"          \
      #name "Size:\n"                               \
      ".long 1f - " #name "\n"                      \
      #name ":\n"                                   \
      ".incbin \"" ROOM_DIR "/" file "\"\n"         \
      "1:\n"                                        \
      ".popsection\n")

EMBED_ROOM(driveInRoom, "drive_in.room");
EMBED_ROOM(grandCinemaRoom, "grand_cinema.room");
EMBED_ROOM(screeningRoom, "screening.room");
EMBED_ROOM(cinemaRoom, "cinema.room");
EMBED_ROOM(independentCinemaRoom, "independent_cinema.room");
#undef EMBED_ROOM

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

static_assert(sizeof(Header) == 24 && sizeof(Seat) == 76 && sizeof(Vec3) == 12 && sizeof(RoomVertex) == 32);

constexpr uint32_t kBatch = 64 * 3;

// A plane below the view of a seated viewer looking at the screen. Its
// slope is just an optimisation: a lower gaze falls back to forwardRadius.
constexpr Vec3 kScreenNormal{0, 1, -1.95f};
constexpr float kScreenBase = -0.02f;

RoomAsset::Bounds bounds(const RoomAsset& room, size_t first, size_t end) {
  const Vec3 p = room.vertices[room.indices[first]].position;
  RoomAsset::Bounds box{p, p};
  for (size_t i = first + 1; i < end; ++i) {
    const Vec3 v = room.vertices[room.indices[i]].position;
    box.low = {std::min(box.low.x, v.x), std::min(box.low.y, v.y), std::min(box.low.z, v.z)};
    box.high = {std::max(box.high.x, v.x), std::max(box.high.y, v.y), std::max(box.high.z, v.z)};
  }
  return box;
}

float distanceSquared(const RoomAsset::Bounds& box, Vec3 p) {
  const Vec3 delta{p.x - std::clamp(p.x, box.low.x, box.high.x),
                   p.y - std::clamp(p.y, box.low.y, box.high.y),
                   p.z - std::clamp(p.z, box.low.z, box.high.z)};
  return dot(delta, delta);
}

RoomAsset auditorium(RoomAsset room) {
  // Use the same boxes to find triangles near each seat at load time.
  // Only exclude a triangle if its entire box is below the plane. Keep
  // the packer's millimetre of clearance at both boundaries.
  for (size_t i = 0; i < room.indices.size(); i += kBatch) {
    const size_t end = std::min(i + kBatch, room.indices.size());
    room.batches.push_back(bounds(room, i, end));
  }
  for (RoomSeat& seat : room.seats) {
    float nearest = 4.0f;  // No need to search beyond two metres.
    for (size_t i = 0; i < room.batches.size(); ++i) {
      if (distanceSquared(room.batches[i], seat.eye) >= nearest) continue;
      const size_t end = std::min((i + 1) * kBatch, room.indices.size());
      for (size_t j = i * kBatch; j < end; j += 3) {
        const auto box = bounds(room, j, j + 3);
        const Vec3 top{0, box.high.y, box.low.z};
        if (dot(kScreenNormal, top - seat.eye) >= kScreenBase - 0.001f)
          nearest = std::min(nearest, distanceSquared(box, seat.eye));
      }
    }
    seat.screenRadius = std::sqrt(nearest) - 0.001f;
  }
  return room;
}

RoomAsset unpack(const uint8_t* data, size_t size, RoomScreen screen) {
  Header h;
  if (size < sizeof(h)) {
    std::fprintf(stderr, "Incomplete room header (%zu bytes)\n", size);
    return {};
  }
  std::memcpy(&h, data, sizeof(h));
  const size_t markerRow = sizeof(Vec3) * h.seats;
  const size_t vertexBytes = sizeof(RoomVertex) * h.vertices;
  const size_t indexBytes = sizeof(uint32_t) * h.indices;
  const size_t pixels = size_t(h.width) * h.height * 4;
  if (std::memcmp(h.magic, "VRR4", 4) || !h.seats || !h.vertices || !h.indices ||
      !h.width || !h.height || h.width > 4096 || h.height > 4096 ||
      h.seats > size / markerRow ||
      sizeof(h) + h.seats * (sizeof(Seat) + markerRow) + vertexBytes + indexBytes + pixels != size) {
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
                          seat.halfExtent, seat.radius, seat.forwardRadius, {}});
    data += sizeof(seat);
  }
  // The packer resolves the ring's depth from every seat to every other.
  for (RoomSeat& from : room.seats) {
    from.markers.resize(h.seats);
    std::memcpy(from.markers.data(), data, markerRow);
    data += markerRow;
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
  return room;
}

}  // namespace

const RoomAsset* roomAsset(Environment environment) {
  if (environment == Environment::DriveIn) {
    constexpr RoomScreen screen{20.0f, 11.25f, 20.0f, 7.25f, 0.0f};
    static const RoomAsset room = unpack(driveInRoom, driveInRoomSize, screen);
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::GrandCinema) {
    constexpr RoomScreen screen{27.0f, 18.0f, 18.425f, 5.39f, 0.0f};
    static const RoomAsset room = auditorium(unpack(grandCinemaRoom, grandCinemaRoomSize, screen));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::ScreeningRoom) {
    constexpr RoomScreen screen{4.98f, 2.80125f, 5.10f, 0.40f, 0.0f};
    static const RoomAsset room = unpack(screeningRoom, screeningRoomSize, screen);
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::Cinema) {
    constexpr RoomScreen screen{16.0f, 9.0f, 13.4f, 1.94f, 0.0f};
    static const RoomAsset room = auditorium(unpack(cinemaRoom, cinemaRoomSize, screen));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::IndependentCinema) {
    constexpr RoomScreen screen{10.0f, 5.625f, 11.25f, 1.2225f, 0.0f};
    static const RoomAsset room = unpack(independentCinemaRoom, independentCinemaRoomSize, screen);
    return room.seats.empty() ? nullptr : &room;
  }
  return nullptr;
}

uint32_t RoomAsset::firstIndex(const Mat4& clip) const {
  if (batches.empty()) return 0;
  // Each side of the frustum is w +/- x or w +/- y in clip space.
  // Reject only if even the most favourable corner is outside one plane.
  const auto plane = [&](int row, float sign) {
    const auto value = [&](int c) { return clip.m[c + 3] + sign * clip.m[c + row]; };
    return std::array<float, 4>{value(0), value(4), value(8), value(12)};
  };
  const auto sides = {plane(0, 1), plane(0, -1), plane(1, 1), plane(1, -1)};
  for (size_t i = 0; i < batches.size(); ++i) {
    const auto outside = [&](const auto& p) {
      const auto& [lo, hi] = batches[i];
      return p[0] * (p[0] < 0 ? lo.x : hi.x) + p[1] * (p[1] < 0 ? lo.y : hi.y) +
                 p[2] * (p[2] < 0 ? lo.z : hi.z) + p[3] < -0.001f;
    };
    if (std::none_of(sides.begin(), sides.end(), outside)) return i * kBatch;
  }
  return indices.size();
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
  // The whole view must stay on the screen side of the plane, including
  // its lowest corner after pitch and roll, and the eye itself.
  const Vec3 n = transformDir(transposedRotation(axes), kScreenNormal);
  const bool above = !batches.empty() &&
                     std::min(n.x * eye.tanLeft, n.x * eye.tanRight) +
                         std::min(n.y * eye.tanDown, n.y * eye.tanUp) - n.z > 0.001f;
  float distance = 0;
  for (const RoomSeat& seat : seats) {
    const Vec3 offset = position - seat.eye;
    float radius = offset.z <= 0.15f ? seat.forwardRadius : seat.radius;
    if (above && dot(kScreenNormal, offset) >= kScreenBase)
      radius = std::max(radius, seat.screenRadius);
    distance = std::max(distance, radius - length(offset));
  }
  return distance;
}
