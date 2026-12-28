// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "room_occlusion.h"

#include "platform.h"
#include "thread_priority.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>

// A connected sheet of triangles that all face the eye covers a cell of
// directions completely if it covers the cell's centre and none of its
// open edges cross the cell. Moving the eye by `travel` can only uncover a
// point behind the sheet by sweeping the sightline over an open edge. So
// widen those edges by the angle the eye can shift them, and the answer
// holds for every eye position in the sphere without sampling any.
namespace {

constexpr int kCells = 128;          // per side of each cube face, 0.7 degrees at its centre
constexpr float kNearest = 0.3f;     // well beyond the near plane, even in the view's corners
constexpr float kPixels = 0.0015f;   // rasterization, about 1.5 pixels
constexpr float kDepthSteps = 0.0011f;  // two steps of D16 between inverse distances
constexpr float kFar = std::numeric_limits<float>::infinity();
// Occluders stay this many times the eye travel away. An edge then shifts
// by at most 11.7 degrees, less than the 13.6 kept beyond each cube face.
constexpr float kClear = 5;
constexpr float kBeyondFace = 2;

using Links = std::vector<int32_t>;

// Night parts follow all opaque parts, distant first.
uint32_t opaqueIndices(const RoomAsset& room) {
  for (const auto& part : room.parts)
    if (part.kind == RoomAsset::Part::kNight) return part.first;
  return room.indices.size();
}

// The one triangle on the other side of each edge, or -1. Corners match by
// position. UV seams split vertices without opening the surface.
Links links(const RoomAsset& room) {
  const auto& v = room.vertices;
  const size_t count = opaqueIndices(room);
  std::vector<uint32_t> order(room.vertexCount), corner(room.vertexCount);
  std::iota(order.begin(), order.end(), 0u);
  const auto before = [&](uint32_t a, uint32_t b) {
    const Vec3 p = v[a].position, q = v[b].position;
    return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z < q.z;
  };
  std::sort(order.begin(), order.end(), before);
  for (size_t i = 0; i < order.size(); ++i)
    corner[order[i]] = i && !before(order[i - 1], order[i]) ? corner[order[i - 1]] : order[i];

  struct Edge {
    uint64_t key;
    uint32_t at;
    bool reversed;
  };
  std::vector<Edge> edges(count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t a = corner[room.indices[i]], b = corner[room.indices[i - i % 3 + (i + 1) % 3]];
    edges[i] = {uint64_t(std::min(a, b)) << 32 | std::max(a, b), i, a > b};
  }
  std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.key < b.key; });
  Links across(count, -1);
  for (size_t i = 0, end; i < count; i = end) {
    for (end = i + 1; end < count && edges[end].key == edges[i].key;) ++end;
    if (end - i != 2 || edges[i].reversed == edges[i + 1].reversed) continue;
    across[edges[i].at] = edges[i + 1].at / 3;
    across[edges[i + 1].at] = edges[i].at / 3;
  }
  return across;
}

const Links& roomLinks(const RoomAsset& room) {
  static std::mutex mutex;
  static std::map<const RoomAsset*, Links> all;
  const std::lock_guard lock(mutex);
  auto& found = all[&room];
  if (found.empty()) found = links(room);
  return found;
}

// Coordinates on one cube face: across, up, and depth along its axis.
Vec3 onFace(int face, Vec3 p) {
  const float s = face & 1 ? -1.0f : 1.0f;
  return face < 2 ? Vec3{p.y, p.z, s * p.x} : face < 4 ? Vec3{p.z, p.x, s * p.y} : Vec3{p.x, p.y, s * p.z};
}

struct Shape {
  Vec3 p[8];
  int count = 0;
};

bool behind(const Vec3 (&q)[3]) { return q[0].z <= 0 && q[1].z <= 0 && q[2].z <= 0; }

// The faces a triangle can appear on: one if a single face holds it all.
struct Faces {
  int first = 0, end = 6;
};
Faces facesOf(const Vec3 (&p)[3]) {
  const Vec3 a{std::abs(p[0].x), std::abs(p[0].y), std::abs(p[0].z)};
  const int axis = a.x > a.y && a.x > a.z ? 0 : a.y > a.z ? 1 : 2;
  const int face = 2 * axis + ((axis == 0 ? p[0].x : axis == 1 ? p[0].y : p[0].z) < 0);
  for (Vec3 v : p) {
    const Vec3 q = onFace(face, v);
    if (std::max(std::abs(q.x), std::abs(q.y)) >= 0.999f * q.z) return {};
  }
  return {face, face + 1};
}

// Keep the part with |x| and |y| at most `reach` times the depth.
bool clip(Shape& shape, float reach) {
  for (int side = 0; side < 4; ++side) {
    float d[8];
    int out = 0;
    for (int i = 0; i < shape.count; ++i) {
      const float along = side < 2 ? shape.p[i].x : shape.p[i].y;
      d[i] = reach * shape.p[i].z + (side & 1 ? -along : along);
      out += d[i] < 0;
    }
    if (out == shape.count) return false;
    if (!out) continue;
    Shape kept;
    for (int i = 0; i < shape.count; ++i) {
      const int next = (i + 1) % shape.count;
      if (d[i] >= 0) kept.p[kept.count++] = shape.p[i];
      if ((d[i] < 0) != (d[next] < 0) && (shape.count > 2 || i == 0))
        kept.p[kept.count++] = shape.p[i] + (shape.p[next] - shape.p[i]) * (d[i] / (d[i] - d[next]));
    }
    shape = kept;
    if (shape.count < 2) return false;
  }
  return true;
}

int cell(float at) { return static_cast<int>(std::clamp((at + 1) * (kCells / 2), 0.0f, kCells - 1.0f)); }
float edge(int i) { return i * (2.0f / kCells) - 1; }

// Every cell the clipped shape touches after widening it by `margin`.
// Stops early if `visit` returns false.
template <typename Visit>
bool touch(const Shape& shape, float margin, Visit visit) {
  margin += 1e-5f;
  std::array<std::array<float, 2>, 8> q;
  float low = kFar, high = -kFar;
  for (int i = 0; i < shape.count; ++i) {
    q[i] = {shape.p[i].x / shape.p[i].z, shape.p[i].y / shape.p[i].z};
    low = std::min(low, q[i][1]);
    high = std::max(high, q[i][1]);
  }
  if (low - margin > 1 || high + margin < -1) return true;
  const int first = cell(low - margin), last = cell(high + margin);
  if (first == last) {  // most triangles are smaller than a cell
    float left = kFar, right = -kFar;
    for (int i = 0; i < shape.count; ++i) {
      left = std::min(left, q[i][0]);
      right = std::max(right, q[i][0]);
    }
    if (left - margin > 1 || right + margin < -1) return true;
    for (int column = cell(left - margin), end = cell(right + margin); column <= end; ++column)
      if (!visit(first, column)) return false;
    return true;
  }
  for (int row = first; row <= last; ++row) {
    const float bottom = edge(row) - margin, top = edge(row + 1) + margin;
    float left = kFar, right = -kFar;
    for (int i = 0; i < shape.count; ++i) {
      auto a = q[i], b = q[(i + 1) % shape.count];
      if (a[1] > b[1]) std::swap(a, b);
      if (b[1] < bottom || a[1] > top) continue;
      const float slope = b[1] > a[1] ? (b[0] - a[0]) / (b[1] - a[1]) : 0;
      const float from = a[1] < bottom ? a[0] + slope * (bottom - a[1]) : a[0];
      const float to = b[1] > top ? a[0] + slope * (top - a[1]) : b[0];
      left = std::min({left, from, to});
      right = std::max({right, from, to});
    }
    if (left - margin > 1 || right + margin < -1) continue;
    for (int column = cell(left - margin), end = cell(right + margin); column <= end; ++column)
      if (!visit(row, column)) return false;
  }
  return true;
}

float depthRange(const Shape& shape, float sign) {
  float d = -kFar;
  for (int i = 0; i < shape.count; ++i) d = std::max(d, sign * shape.p[i].z);
  return sign * d;
}

struct Plane {
  Vec3 n;
  float h;
  // The largest or smallest value of n.(x, y, 1) in a cell.
  float most(int row, int column, float sign) const {
    return n.z + n.x * edge(column + (sign * n.x > 0)) + n.y * edge(row + (sign * n.y > 0));
  }
};

float segmentDistance(Vec3 a, Vec3 b) {
  const Vec3 d = b - a;
  const float t = std::clamp(-dot(a, d) / std::max(dot(d, d), 1e-12f), 0.0f, 1.0f);
  return length(a + d * t);
}

enum class Side : uint8_t { Front, Unsure, Back, Outline };

}  // namespace

std::vector<bool> RoomOcclusion::hidden(const RoomAsset& room, Vec3 centre, float travel) {
  const Links& across = roomLinks(room);
  const uint32_t opaque = opaqueIndices(room) / 3;
  uint32_t distant = opaque;
  for (const auto& part : room.parts)
    if (part.distant) distant = part.end / 3;
  const uint32_t count = room.indices.size() / 3;
  const auto corner = [&](uint32_t t, int i) {
    const Vec3 p = room.vertices[room.indices[3 * t + i]].position;
    return t >= opaque && t < distant ? p : p - centre;  // those travel with the eye
  };

  // Sheets of adjacent triangles that face every eye position.
  std::vector<Side> side(count);
  std::vector<uint32_t> sheet(opaque);
  std::iota(sheet.begin(), sheet.end(), 0u);
  const auto root = [&](uint32_t t) {
    while (sheet[t] != t) t = sheet[t] = sheet[sheet[t]];
    return t;
  };
  for (uint32_t t = 0; t < count; ++t) {
    if (room.outline(3 * t)) {
      // Two coincident corners until the shader opens the ribbon. Even
      // their cross product can have a sign after a fused multiply-add.
      side[t] = Side::Outline;
      continue;
    }
    const Vec3 a = corner(t, 0), n = cross(corner(t, 1) - a, corner(t, 2) - a);
    const float d = -dot(n, a), slack = (t >= opaque && t < distant ? 0 : travel + 1e-4f) * length(n);
    side[t] = d > slack ? Side::Front : d < -slack ? Side::Back : Side::Unsure;
    if (t >= opaque || side[t] != Side::Front) continue;
    const Vec3 b = corner(t, 1), c = corner(t, 2);
    const Vec3 nearest{std::clamp(0.0f, std::min({a.x, b.x, c.x}), std::max({a.x, b.x, c.x})),
                       std::clamp(0.0f, std::min({a.y, b.y, c.y}), std::max({a.y, b.y, c.y})),
                       std::clamp(0.0f, std::min({a.z, b.z, c.z}), std::max({a.z, b.z, c.z}))};
    if (length(nearest) < std::max(kNearest, kClear * travel)) side[t] = Side::Unsure;
  }
  for (uint32_t t = 0; t < opaque; ++t)
    for (int i = 0; side[t] == Side::Front && i < 3; ++i)
      if (const int32_t other = across[3 * t + i]; other >= 0 && side[other] == Side::Front)
        sheet[root(t)] = root(other);
  std::vector<uint32_t> order;
  std::vector<float> size(opaque);  // solid angle, roughly
  for (uint32_t t = 0; t < opaque; ++t) {
    if (side[t] != Side::Front) continue;
    sheet[t] = root(t);
    order.push_back(t);
    const Vec3 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
    const float x = length(a), y = length(b), z = length(c);
    const float close = std::min({x, y, z});
    size[sheet[t]] += std::abs(dot(a, cross(b, c))) / (2 * close * close * close);
  }
  // A small sheet costs as much to search as it could save.
  constexpr float kSmallest = 64.0f * 4 / (kCells * kCells) / 5.2f;
  order.erase(std::remove_if(order.begin(), order.end(), [&](uint32_t t) { return size[sheet[t]] < kSmallest; }),
              order.end());
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return sheet[a] < sheet[b]; });

  // The distance beyond which everything in a cell is hidden, along the
  // axis of its cube face.
  constexpr size_t kAll = 6 * kCells * kCells;
  std::vector<float> beyond(kAll, kFar);
  struct Cell {
    float depth = 0;
    bool covered = false, open = false;
  };
  std::vector<Cell> cells(kAll);
  std::vector<uint32_t> used;
  const auto cellAt = [&](int face, int row, int column) -> Cell& {
    const uint32_t at = (face * kCells + row) * kCells + column;
    Cell& c = cells[at];
    if (!c.depth && !c.open) used.push_back(at);
    return c;
  };
  for (size_t i = 0; i < order.size(); ++i) {
    const uint32_t t = order[i];
    const Vec3 p[3] = {corner(t, 0), corner(t, 1), corner(t, 2)};
    const Faces faces = facesOf(p);
    for (int face = faces.first; face < faces.end; ++face) {
      const Vec3 q[3] = {onFace(face, p[0]), onFace(face, p[1]), onFace(face, p[2])};
      if (behind(q)) continue;
      Shape shape{{q[0], q[1], q[2]}, 3};
      if (clip(shape, 1)) {
        const Vec3 n = cross(q[1] - q[0], q[2] - q[0]);
        const Plane plane{n, dot(n, q[0])};
        const float sign = plane.h < 0 ? -1.0f : 1.0f;
        Vec3 sides[3] = {cross(q[0], q[1]), cross(q[1], q[2]), cross(q[2], q[0])};
        for (Vec3& side : sides) side = normalize(side) * sign;
        const float farthest = depthRange(shape, 1);
        touch(shape, 0, [&](int row, int column) {
          Cell& c = cellAt(face, row, column);
          const float slope = sign * plane.most(row, column, -sign);
          c.depth = std::max(c.depth, slope > 0 ? std::min(farthest, sign * plane.h / slope) : farthest);
          const Vec3 middle{edge(column) + 1.0f / kCells, edge(row) + 1.0f / kCells, 1};
          c.covered |= dot(sides[0], middle) > 1e-6f && dot(sides[1], middle) > 1e-6f && dot(sides[2], middle) > 1e-6f;
          return true;
        });
      }
    }
    for (int j = 0; j < 3; ++j) {
      const int32_t other = across[3 * t + j];
      if (other >= 0 && side[other] == Side::Front) continue;
      const Vec3 from = p[j], along = p[(j + 1) % 3] - from;
      // A long edge shifts more at its near end. Take it in pieces.
      const int pieces = std::clamp(static_cast<int>(2 * length(along) / segmentDistance(from, from + along)), 1, 16);
      for (int k = 0; k < pieces; ++k) {
        const Vec3 u = from + along * (float(k) / pieces), v = from + along * (float(k + 1) / pieces);
        const float shift = std::tan(std::asin(travel / segmentDistance(u, v)) + kPixels);
        for (int face = 0; face < 6; ++face) {
          Shape line{{onFace(face, u), onFace(face, v)}, 2};
          if (!clip(line, kBeyondFace)) continue;
          float reach = 0;
          for (int m = 0; m < 2; ++m) reach = std::max(reach, std::hypot(line.p[m].x, line.p[m].y) / line.p[m].z);
          // tan(a + b) - tan(a), the most a cone widens on the face
          touch(line, shift * (1 + reach * reach) / (1 - reach * shift), [&](int row, int column) {
            cellAt(face, row, column).open = true;
            return true;
          });
        }
      }
    }
    if (i + 1 < order.size() && sheet[order[i + 1]] == sheet[t]) continue;
    for (const uint32_t at : used) {
      if (cells[at].covered && !cells[at].open) beyond[at] = std::min(beyond[at], cells[at].depth);
      cells[at] = {};
    }
    used.clear();
  }

  std::vector<bool> hidden(count);
  for (uint32_t t = 0; t < count; ++t) {
    bool all = true;
    const Vec3 p[3] = {corner(t, 0), corner(t, 1), corner(t, 2)};
    const Faces faces = side[t] == Side::Back ? Faces{0, 0} : facesOf(p);
    if (side[t] == Side::Outline) {
      // Both halves start with the same two endpoints. Only discard when
      // one cube face covers the entire expanded strip, including eye travel.
      if (faces.end != faces.first + 1) continue;
      const int face = faces.first;
      const Vec3 a = onFace(face, p[0]), b = onFace(face, p[1]);
      const float pad = RoomAsset::kOutlineOffset * (std::max(length(a), length(b)) + travel);
      const float near = std::min(a.z, b.z) - pad;
      const float extent = std::max({std::abs(a.x), std::abs(a.y), std::abs(b.x), std::abs(b.y)});
      if (near <= 2 * travel || extent + pad >= near) continue;
      // In x/z and y/z, numerator and denominator can each move by pad.
      hidden[t] = touch(Shape{{a, b}, 2}, 2 * pad / near, [&](int row, int column) {
        return 1 / beyond[(face * kCells + row) * kCells + column] > 1 / near + kDepthSteps;
      });
      continue;
    }
    for (int face = faces.first; all && face < faces.end; ++face) {
      const Vec3 q[3] = {onFace(face, p[0]), onFace(face, p[1]), onFace(face, p[2])};
      if (behind(q)) continue;
      Shape shape{{q[0], q[1], q[2]}, 3};
      if (!clip(shape, 1)) continue;
      const Vec3 n = cross(q[1] - q[0], q[2] - q[0]);
      const Plane plane{n, dot(n, q[0])};
      const float sign = plane.h < 0 ? -1.0f : 1.0f, nearest = depthRange(shape, -1);
      all = nearest > 2 * travel && touch(shape, 0, [&](int row, int column) {
        const float slope = sign * plane.most(row, column, sign);
        const float depth = slope > 0 ? std::max(nearest, sign * plane.h / slope) : nearest;
        return 1 / beyond[(face * kCells + row) * kCells + column] > 1 / depth + kDepthSteps;
      });
    }
    hidden[t] = all;
  }
  return hidden;
}

RoomOcclusion::~RoomOcclusion() {
  if (job_.valid()) job_.wait();  // it writes to the mapped buffer
  if (!gpu_) return;
  gpu_->destroyNow(next_.visible.indices);
  for (Search& found : found_) gpu_->retire(found.visible.indices);
}

const RoomOcclusion::Visible* RoomOcclusion::visible(GpuContext& gpu, const RoomAsset& room, Vec3 eye,
                                                     double time) {
  using namespace std::chrono_literals;
  if (!kStandaloneHeadset || failed_) return nullptr;
  gpu_ = &gpu;
  if (job_.valid() && job_.wait_for(0s) == std::future_status::ready) {
    try {
      job_.get();
      gpu.flush(next_.visible.indices, 0, next_.visible.indices.size);
      gpu.retire(found_[1].visible.indices);
      found_[1] = std::move(found_[0]);
      found_[0] = std::move(next_);
    } catch (const std::exception& error) {
      std::fprintf(stderr, "Finding hidden parts of the room: %s\n", error.what());
      gpu.destroyNow(next_.visible.indices);
      failed_ = true;
    }
    next_ = {};
  }
  const auto covers = [&](const Search& found) {
    return found.room == &room && length(eye - found.centre) <= kTravel;
  };
  // A search during a lean or a turn is out of date before it finishes.
  if (length(eye - still_) > 0.003f || time < stillSince_) {
    still_ = eye;
    stillSince_ = time;
  }
  if (!covers(found_[0]) && covers(found_[1])) std::swap(found_[0], found_[1]);
  const bool useList = covers(found_[0]);
  if (useList != active_) {
    active_ = useList;
    std::printf("Room visibility list: %s\n", active_ ? "active" : "inactive");
  }
  if (useList) return &found_[0].visible;
  const auto now = std::chrono::steady_clock::now();
  if (time - stillSince_ < 0.5 || failed_ || job_.valid() || now < retry_) return nullptr;
  retry_ = now + 15s;

  next_.room = &room;
  next_.centre = eye;
  if (!gpu.createBuffer(room.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true,
                        next_.visible.indices, "visible room triangles")) {
    failed_ = true;
    return nullptr;
  }
  const auto search = [this] {
    runInBackground(Background::Decoding);  // off the compositor's cores
    const auto start = std::chrono::steady_clock::now();
    const RoomAsset& asset = *next_.room;
    const std::vector<bool> gone = hidden(asset, next_.centre, kTravel);
    auto* out = static_cast<uint32_t*>(next_.visible.indices.mapped);
    auto& before = next_.visible.before;
    before.resize(gone.size() + 1);
    uint32_t kept = 0;
    for (size_t t = 0; t < gone.size(); ++t) {
      before[t] = kept;
      if (gone[t]) continue;
      std::copy_n(asset.indices.data() + 3 * t, 3, out + kept);
      kept += 3;
    }
    before.back() = kept;
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
    std::printf("Room: %zu of %zu triangles can't be seen from here (%.0f ms)\n", gone.size() - kept / 3,
                gone.size(), took.count());
  };
  try {
    job_ = std::async(std::launch::async, search);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "Starting room visibility search: %s\n", error.what());
    gpu.destroyNow(next_.visible.indices);
    failed_ = true;
  }
  return nullptr;
}
