// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "platform.h"
#include "room_asset.h"
#include "room_storage.h"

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
EMBED_ROOM(hillsRoom, "hills.room");
EMBED_ROOM(lodgeRoom, "lodge.room");
EMBED_ROOM(stationRoom, "station.room");
EMBED_ROOM(treehouseRoom, "treehouse.room");
EMBED_ROOM(grandCinemaRoom, "grand_cinema.room");
EMBED_ROOM(screeningRoom, "screening.room");
EMBED_ROOM(cinemaRoom, "cinema.room");
EMBED_ROOM(independentCinemaRoom, "independent_cinema.room");
EMBED_ROOM(nightCard, "cards/night.jpg");
EMBED_ROOM(afterglowCard, "cards/afterglow.jpg");
EMBED_ROOM(steamCard, "cards/steamvr.jpg");
EMBED_ROOM(homeCard, "cards/home.jpg");
EMBED_ROOM(indieCard, "cards/indie.jpg");
EMBED_ROOM(cinemaCard, "cards/cinema.jpg");
EMBED_ROOM(grandCard, "cards/grand.jpg");
EMBED_ROOM(driveCard, "cards/drive.jpg");
EMBED_ROOM(hillsCard, "cards/hills.jpg");
EMBED_ROOM(lodgeCard, "cards/lodge.jpg");
EMBED_ROOM(stationCard, "cards/station.jpg");
EMBED_ROOM(treehouseCard, "cards/treehouse.jpg");
#undef EMBED_ROOM

const EnvironmentCard kEnvironmentCards[] = {
    {Environment::NightSky, nightCard, nightCardSize},
    {Environment::Afterglow, afterglowCard, afterglowCardSize},
    {Environment::SteamVr, steamCard, steamCardSize},
    {Environment::None, nullptr, 0},
    {Environment::ScreeningRoom, homeCard, homeCardSize},
    {Environment::IndependentCinema, indieCard, indieCardSize},
    {Environment::Cinema, cinemaCard, cinemaCardSize},
    {Environment::GrandCinema, grandCard, grandCardSize},
    {Environment::DriveIn, driveCard, driveCardSize},
    {Environment::Hills, hillsCard, hillsCardSize},
    {Environment::SnowLodge, lodgeCard, lodgeCardSize},
    {Environment::SpaceStation, stationCard, stationCardSize},
    {Environment::Treehouse, treehouseCard, treehouseCardSize},
};
static_assert(std::size(kEnvironmentCards) == kEnvironmentCount);

namespace {

// packaging/rooms/pack.py emits the native vertex and index layouts on both
// targets, and compress.cpp the atlas as the GPU reads it. Only these
// built-in assets are read.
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
constexpr float kEyeTravel = 0.012f;
constexpr float kSetback = kEyeTravel + 0.001f;

// A plane below the view of a seated viewer looking at the screen. Its
// slope is just an optimisation: a lower gaze falls back to forwardRadius.
constexpr Vec3 kScreenNormal{0, 1, -1.95f};
constexpr float kScreenBase = -0.02f;

void include(RoomAsset::Bounds& box, Vec3 v) {
  box.low = {std::min(box.low.x, v.x), std::min(box.low.y, v.y), std::min(box.low.z, v.z)};
  box.high = {std::max(box.high.x, v.x), std::max(box.high.y, v.y), std::max(box.high.z, v.z)};
}

RoomAsset::Bounds bounds(const RoomAsset& room, size_t first, size_t end) {
  const Vec3 p = room.vertices[room.indices[first]].position;
  RoomAsset::Bounds box{p, p};
  for (size_t i = first + 1; i < end; ++i) include(box, room.vertices[room.indices[i]].position);
  return box;
}

Vec3 closest(const RoomAsset::Bounds& box, Vec3 p) {
  return {std::clamp(p.x, box.low.x, box.high.x), std::clamp(p.y, box.low.y, box.high.y),
          std::clamp(p.z, box.low.z, box.high.z)};
}

float distanceSquared(const RoomAsset::Bounds& box, Vec3 p) {
  const Vec3 delta = p - closest(box, p);
  return dot(delta, delta);
}

RoomAsset batched(RoomAsset room) {
  for (size_t i = 0; i < room.indices.size(); i += kBatch)
    room.batches.push_back(bounds(room, i, std::min(i + kBatch, room.indices.size())));
  return room;
}

RoomAsset auditorium(RoomAsset room) {
  // Use the same boxes to find triangles near each seat at load time.
  // Only exclude a triangle if its entire box is below the plane. Keep
  // the packer's millimetre of clearance at both boundaries.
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

void layOutAtlas(RoomAsset& room, uint32_t width, uint32_t height) {
  room.atlasBytes = 0;
  while (true) {
    room.levels.push_back({width, height, room.atlasBytes});
    room.atlasBytes += size_t((width + 3) / 4) * ((height + 3) / 4) * 16;
    if (width <= 1 && height <= 1) return;
    width = std::max(1u, width / 2);
    height = std::max(1u, height / 2);
  }
}

RoomAsset unpack(const uint8_t* data, size_t size, RoomScreen screen) {
  Header h;
  if (size < sizeof(h)) {
    std::fprintf(stderr, "Incomplete room header (%zu bytes)\n", size);
    return {};
  }
  std::memcpy(&h, data, sizeof(h));
  const size_t markerRow = sizeof(Vec3) * h.seats;
  const size_t headerBytes = sizeof(h) + h.seats * (sizeof(Seat) + markerRow);
  if (std::memcmp(h.magic, "VRP1", 4) || !h.seats || !h.vertices || !h.indices || h.indices % 3 ||
      !h.width || !h.height || h.width > 16384 || h.height > 16384 ||
      h.seats > size / markerRow || headerBytes > size) {
    std::fprintf(stderr, "Invalid room (%zu bytes, %u seats, %u vertices, %u indices, %ux%u)\n",
                 size, h.seats, h.vertices, h.indices, h.width, h.height);
    return {};
  }

  RoomAsset room;
  if (!readPackedMesh(room, data, size, headerBytes, h.vertices, h.indices)) {
    std::fprintf(stderr, "Invalid compressed room mesh (%zu bytes)\n", size);
    return {};
  }
  layOutAtlas(room, h.width, h.height);
  room.screen = screen;
  data += sizeof(h);
  room.seats.reserve(h.seats);
  for (uint32_t i = 0; i < h.seats; ++i) {
    Seat seat;
    std::memcpy(&seat, data, sizeof(seat));
    if (!std::memchr(seat.id, 0, sizeof seat.id)) {
      std::fprintf(stderr, "Invalid room seat ID\n");
      return {};
    }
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
  return room;
}

// Treehouse can have solid furniture in front of the boards. After that
// each kind must be in one run, in the order of Part::Kind.
RoomAsset withParts(RoomAsset room, Environment environment) {
  using Part = RoomAsset::Part;
  if (room.bed) {
    *room.bed = batched(withParts(std::move(*room.bed), environment));
    if (room.bed->indices.empty()) return {};
  }
  room.hasOutlines = environment == Environment::Treehouse;
  const auto sky = [&](uint32_t index) {
    const auto& vertex = room.vertices[room.indices[index]];
    constexpr uint8_t dark[2][4]{};
    return vertex.tint[3] == 5 && !std::memcmp(vertex.zones, dark, sizeof dark);
  };
  for (uint32_t i = 0; i < room.indices.size(); i += 3) {
    const RoomVertex& v = room.vertices[room.indices[i]];
    const uint8_t finish = v.tint[3];
    const bool night = finish > 250, distant = night && environment != Environment::Treehouse && v.zones[0][0] > 127;
    const bool detail = environment == Environment::SpaceStation ? finish < 8
        : (environment == Environment::SnowLodge || environment == Environment::Treehouse) && finish == 16;
    const Part::Kind kind = night ? Part::kNight : detail ? Part::kDetail : Part::kSolid;
    if (environment == Environment::Treehouse && !night)
      room.skyIndices = !detail && sky(i) && sky(i + 1) && sky(i + 2) ? room.skyIndices + 3 : 0;
    if (!room.parts.empty()) {
      Part& last = room.parts.back();
      if (kind == last.kind && distant == last.distant) {
        last.end = i + 3;
        continue;
      }
      const bool afterFurniture = environment == Environment::Treehouse && last.first == 0 &&
                                  last.kind == Part::kSolid && detail;
      if ((kind < last.kind && !afterFurniture) || (kind == last.kind && distant)) {
        std::fprintf(stderr, "Invalid room triangles\n");
        return {};
      }
    }
    room.parts.push_back({i, i + 3, kind, distant});
  }
  return room;
}

RoomAsset treehouse(const uint8_t* data, size_t size, RoomScreen screen) {
  auto room = unpack(data, size, screen);
  std::vector<uint8_t> masks;
  if (room.seats.size() != 2 || std::strcmp(room.seats[0].id, "nest") ||
      std::strcmp(room.seats[1].id, "bed") || !readSeatMesh(room, masks)) {
    std::fprintf(stderr, "Invalid Treehouse seats or triangle masks\n");
    return {};
  }
  room = batched(withParts(std::move(room), Environment::Treehouse));
  if (!room.bed || !kStandaloneHeadset) return room;

  const uint8_t* mask = masks.data();
  size_t offset = room.indices.size() + room.bed->indices.size();
  for (RoomAsset* seat : {&room, room.bed.get()}) {
    RoomAsset mesh{};
    mesh.screen = room.screen;
    mesh.vertices = room.vertices;
    mesh.vertexCount = room.vertexCount;
    mesh.firstIndex = static_cast<uint32_t>(offset);
    mesh.indices.reserve(seat->indices.size());
    for (size_t t = 0; t < seat->indices.size() / 3; ++t) {
      if (mask[t / 8] & (1u << (t % 8))) continue;
      const auto first = seat->indices.begin() + 3 * t;
      mesh.indices.insert(mesh.indices.end(), first, first + 3);
    }
    if (mesh.indices.empty()) return {};
    mesh.indices.shrink_to_fit();
    offset += mesh.indices.size();
    mask += roomMaskBytes(seat->indices.size());
    seat->seated = std::make_unique<RoomAsset>(batched(withParts(std::move(mesh), Environment::Treehouse)));
    if (seat->seated->parts.size() != seat->parts.size()) return {};
  }
  return room;
}

}  // namespace

const RoomAsset* roomMesh(Environment environment, const RoomSeat* seat) {
  const RoomAsset* room = roomAsset(environment);
  return room && room->bed && seat == &room->seats[1] ? room->bed.get() : room;
}

const RoomAsset* roomAsset(Environment environment) {
  if (environment == Environment::SpaceStation) {
    constexpr RoomScreen screen{3.9f, 2.19375f, 4.0f, 1.53f, 0.0f};
    static const RoomAsset room = [] {
      RoomAsset r = batched(withParts(unpack(stationRoom, stationRoomSize, screen), Environment::SpaceStation));
      // Smaller copies of the atlas mix neighbours into the window's trim.
      r.levels.resize(4);
      return r;
    }();
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::Hills) {
    constexpr RoomScreen screen{3.8f, 2.1375f, 3.8f, 1.22f, 0.0f};
    static const RoomAsset room = batched(withParts(unpack(hillsRoom, hillsRoomSize, screen), environment));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::SnowLodge) {
    constexpr RoomScreen screen{12.0f, 6.75f, 12.5f, 2.26f, 0.0f};
    static const RoomAsset room = batched(withParts(unpack(lodgeRoom, lodgeRoomSize, screen), environment));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::Treehouse) {
    constexpr RoomScreen screen{10.73f, 6.036f, 11.0f, 0.914f, 0.0f};
    static const RoomAsset room = treehouse(treehouseRoom, treehouseRoomSize, screen);
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::DriveIn) {
    constexpr RoomScreen screen{20.0f, 11.25f, 20.0f, 7.25f, 0.0f};
    static const RoomAsset room = batched(unpack(driveInRoom, driveInRoomSize, screen));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::GrandCinema) {
    constexpr RoomScreen screen{27.0f, 18.0f, 18.425f, 5.39f, 0.0f};
    static const RoomAsset room = auditorium(batched(unpack(grandCinemaRoom, grandCinemaRoomSize, screen)));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::ScreeningRoom) {
    constexpr RoomScreen screen{4.98f, 2.80125f, 5.10f, 0.40f, 0.0f};
    static const RoomAsset room = batched(unpack(screeningRoom, screeningRoomSize, screen));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::Cinema) {
    constexpr RoomScreen screen{16.0f, 9.0f, 13.4f, 1.94f, 0.0f};
    static const RoomAsset room = auditorium(batched(unpack(cinemaRoom, cinemaRoomSize, screen)));
    return room.seats.empty() ? nullptr : &room;
  }
  if (environment == Environment::IndependentCinema) {
    constexpr RoomScreen screen{10.0f, 5.625f, 11.25f, 1.2225f, 0.0f};
    static const RoomAsset room = batched(unpack(independentCinemaRoom, independentCinemaRoomSize, screen));
    return room.seats.empty() ? nullptr : &room;
  }
  return nullptr;
}

RoomAsset::Bounds RoomAsset::batchBounds(size_t batch, Vec3 eye) const {
  const Bounds& box = batches[batch];
  if (!hasOutlines || (batch + 1) * kBatch <= parts.back().first) return box;
  const Vec3 a = box.low - eye, b = box.high - eye;
  const Vec3 far{std::max(std::abs(a.x), std::abs(b.x)), std::max(std::abs(a.y), std::abs(b.y)),
                 std::max(std::abs(a.z), std::abs(b.z))};
  const float pad = kOutlineOffset * (length(far) + kEyeTravel);
  const Vec3 margin{pad, pad, pad};
  return {box.low - margin, box.high + margin};
}

RoomAsset::Run RoomAsset::visibleRun(const Mat4& clip, Vec3 eye, uint32_t at, uint32_t end) const {
  // Each side of the frustum is w +/- x or w +/- y in clip space.
  // Reject only if even the most favourable corner is outside one plane.
  const auto plane = [&](int row, float sign) {
    const auto value = [&](int c) { return clip.m[c + 3] + sign * clip.m[c + row]; };
    return std::array<float, 4>{value(0), value(4), value(8), value(12)};
  };
  const auto sides = {plane(0, 1), plane(0, -1), plane(1, 1), plane(1, -1)};
  const auto visible = [&](size_t batch) {
    const Bounds box = batchBounds(batch, eye);
    return std::none_of(sides.begin(), sides.end(), [&](const auto& p) {
      const auto& [lo, hi] = box;
      return p[0] * (p[0] < 0 ? lo.x : hi.x) + p[1] * (p[1] < 0 ? lo.y : hi.y) +
                 p[2] * (p[2] < 0 ? lo.z : hi.z) + p[3] < -0.001f;
    });
  };
  const auto next = [&](uint32_t i) { return (i / kBatch + 1) * kBatch; };
  while (at < end && !visible(at / kBatch)) at = next(at);
  uint32_t stop = at;
  while (stop < end && visible(stop / kBatch)) stop = next(stop);
  at = std::min(at, end);
  return {at, std::min(stop, end) - at};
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

// Widen the view a little so a slight head turn needn't start a new search.
// Each inward-facing plane is also set back by the allowed eye travel.
void RoomClearance::start(const RoomAsset& room, Vec3 origin, const Mat4& axes, const EyeMatrices& eye) {
  room_ = &room;
  centre_ = origin;
  constexpr float extra = 0.07f;
  sides_[0] = {1, 0, eye.tanLeft - extra};
  sides_[1] = {-1, 0, -eye.tanRight - extra};
  sides_[2] = {0, 1, eye.tanDown - extra};
  sides_[3] = {0, -1, -eye.tanUp - extra};
  for (Vec3& n : sides_) n = normalize(transformDir(axes, n));
  next_ = 0;
  nearestSquared_ = 4;  // no search beyond two metres
  searchSquared_ = nearestSquared_;
  axial_ = {nearestSquared_, nearestSquared_, nearestSquared_};
}

bool RoomClearance::covers(Vec3 position, const Mat4& axes, const EyeMatrices& eye) const {
  if (length(position - centre_) > kEyeTravel) return false;
  // All four corner rays must point into every half-space. The eye itself
  // is inside by construction, so this covers the whole view at any depth.
  const Mat4 inverse = transposedRotation(axes);
  for (Vec3 side : sides_) {
    const Vec3 n = transformDir(inverse, side);
    if (std::min(n.x * eye.tanLeft, n.x * eye.tanRight) +
            std::min(n.y * eye.tanDown, n.y * eye.tanUp) - n.z < 0.001f)
      return false;
  }
  return true;
}

// Clip against each side separately. The intersection of the resulting
// boxes still contains the visible part, without the unseen end of a long
// triangle setting the distance.
void RoomClearance::consider(size_t first) {
  Vec3 p[3];
  for (int i = 0; i < 3; ++i)
    p[i] = room_->vertices[room_->indices[first + i]].position - centre_;
  RoomAsset::Bounds box{p[0], p[0]};
  include(box, p[1]);
  include(box, p[2]);
  const bool outline = room_->outline(first);
  if (outline) {
    const float pad = RoomAsset::kOutlineOffset * (std::max(length(p[0]), length(p[1])) + kEyeTravel);
    const Vec3 margin{pad, pad, pad};
    box = {box.low - margin, box.high + margin};
  }
  if (distanceSquared(box, {}) >= searchSquared_) return;
  for (Vec3 side : sides_) {
    if (outline) break;  // clipping the centreline could discard the visible edge
    float d[3];
    int inside = -1;
    for (int i = 0; i < 3; ++i) {
      d[i] = dot(side, p[i]) + kSetback;
      if (d[i] >= 0) inside = i;
    }
    if (inside < 0) return;
    if (d[0] >= 0 && d[1] >= 0 && d[2] >= 0) continue;
    RoomAsset::Bounds part{p[inside], p[inside]};
    for (int i = 0, j = 2; i < 3; j = i++) {
      if (d[i] >= 0) include(part, p[i]);
      if ((d[i] < 0) != (d[j] < 0))
        include(part, p[i] + (p[j] - p[i]) * (d[i] / (d[i] - d[j])));
    }
    box.low = {std::max(box.low.x, part.low.x), std::max(box.low.y, part.low.y), std::max(box.low.z, part.low.z)};
    box.high = {std::min(box.high.x, part.high.x), std::min(box.high.y, part.high.y), std::min(box.high.z, part.high.z)};
  }
  if (box.low.x > box.high.x || box.low.y > box.high.y || box.low.z > box.high.z) return;
  const Vec3 q = closest(box, {});
  const float distance = dot(q, q);
  nearestSquared_ = std::min(nearestSquared_, distance);
  axial_.x = std::min(axial_.x, distance + q.x * q.x);
  axial_.y = std::min(axial_.y, distance + q.y * q.y);
  axial_.z = std::min(axial_.z, distance + q.z * q.z);
  // Look slightly farther for the directional bounds. Anything we skip
  // still has at least this much squared distance, in every direction.
  searchSquared_ = std::min(searchSquared_, 1.35f * nearestSquared_);
}

void RoomClearance::advance() {
  // Limit both the boxes tested and the triangles visited on one refresh.
  // Until the whole room has been checked only the old seat bounds apply.
  const auto& room = *room_;
  const size_t stop = std::min<size_t>(room.batches.size(), next_ + 512);
  int budget = 12;
  while (next_ < stop && budget) {
    const size_t first = next_ * kBatch;
    const auto box = room.batchBounds(next_++, centre_);
    if (distanceSquared(box, centre_) >= searchSquared_) continue;
    const auto outside = [&](Vec3 n) {
      const Vec3 far{n.x < 0 ? box.low.x : box.high.x, n.y < 0 ? box.low.y : box.high.y,
                     n.z < 0 ? box.low.z : box.high.z};
      return dot(n, far - centre_) < -kSetback;
    };
    if (std::any_of(std::begin(sides_), std::end(sides_), outside)) continue;
    --budget;
    const size_t end = std::min(first + kBatch, room.indices.size());
    for (size_t j = first; j < end; j += 3) consider(j);
  }
}

// Moving towards a point shifts it less than moving across it. At range r
// and angle t to the motion u, the angular rate per metre is sin(t)/r,
// at most 1/sqrt(r² + (p.u)²) for the vector p to the point.
// We have minima of r² + (p.axis)² for each room axis. Changing axis to u
// changes the squared projection by at most r² times the sine between
// them, so dividing by 1 + that sine gives a lower bound for u.
float RoomClearance::along(Vec3 movement) const {
  const Vec3 u = normalize(movement);
  const Vec3 s{u.x * u.x, u.y * u.y, u.z * u.z};
  const float best = std::max({axial_.x / (1 + std::sqrt(s.y + s.z)),
                               axial_.y / (1 + std::sqrt(s.x + s.z)),
                               axial_.z / (1 + std::sqrt(s.x + s.y))});
  return std::sqrt(std::min(best, searchSquared_));
}

float RoomClearance::parallaxDistance(const RoomAsset& room, const FloorPose& floor, const EyeMatrices& eye,
                                     const EyeMatrices& drawn) {
  if (room.batches.empty()) return 0;
  const Vec3 now = floor.pointInRoom(eye.position);
  const Mat4 axes = rotation(floor.localToRoom * eye.orientation);
  if (room_ != &room || !covers(now, axes, eye)) start(room, now, axes, eye);
  if (next_ < room.batches.size()) advance();
  const Vec3 then = floor.pointInRoom(drawn.position);
  if (next_ != room.batches.size() || !covers(then, rotation(floor.localToRoom * drawn.orientation), drawn))
    return 0;
  // Throughout the segment both range and projection can change by at
  // most travel. Their joint length changes by at most sqrt(2) times that.
  const float travel = std::max(length(now - centre_), length(then - centre_));
  const float directed = along(floor.directionInRoom(eye.position - drawn.position));
  return std::max(std::sqrt(nearestSquared_) - travel, directed - 1.415f * travel) - 0.001f;
}
