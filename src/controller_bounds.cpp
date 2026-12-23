// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "controller_bounds.h"

#include "eye_state.h"

#include <algorithm>
#include <cmath>

namespace {

// A point in the eye's space: to its right, above it, and ahead of it.
struct Seen {
  float x, y, depth;
};

// A face of the box as it is cut down: four corners, and one more for each
// of the five planes that cut it. Rounding can make a cut add more than
// one, so there is room to spare and add() never writes past it.
struct Polygon {
  static constexpr int kMost = 16;
  Seen points[kMost];
  int count = 0;
  void add(const Seen& point) {
    if (count < kMost) points[count++] = point;
  }
};

// Where a*x + b*y + c*depth >= d.
struct HalfSpace {
  float a, b, c, d;
};

// The part of `polygon` in a half-space, into `kept`.
void keep(const Polygon& polygon, const HalfSpace& h, Polygon& kept) {
  const auto inside = [&](const Seen& p) { return h.a * p.x + h.b * p.y + h.c * p.depth - h.d; };
  kept.count = 0;
  for (int i = 0; i < polygon.count; ++i) {
    const Seen& from = polygon.points[i];
    const Seen& to = polygon.points[(i + 1) % polygon.count];
    const float fromIn = inside(from), toIn = inside(to);
    if (fromIn >= 0) kept.add(from);
    if ((fromIn >= 0) != (toIn >= 0)) {
      const float t = fromIn / (fromIn - toIn);
      kept.add({from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                from.depth + (to.depth - from.depth) * t});
    }
  }
}

// The tangents between which a sphere is seen: its middle `along` an axis
// and `depth` ahead, all of it ahead of the eye. A side that reaches 90°
// from straight ahead or beyond has no bound.
void seenBetween(float along, float depth, float radius, float& low, float& high) {
  constexpr float kUnbounded = 1e6f;
  const float middle = along / depth;
  const float half = radius / std::sqrt(along * along + depth * depth - radius * radius);
  const float lowBelow = 1 + middle * half, highBelow = 1 - middle * half;
  low = lowBelow > 0 ? (middle - half) / lowBelow : -kUnbounded;
  high = highBelow > 0 ? (middle + half) / highBelow : kUnbounded;
}

// What the eye sees of a box's faces, each cut to the view. Whichever way
// the eye looks at the box, it ends at a face.
bool seenFaces(const Seen corners[8], const EyeMatrices& eye, float nearest, SeenBox& out) {
  static constexpr int kFaces[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1},
                                       {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
  // The near plane first: beyond it every depth is positive.
  const HalfSpace view[] = {{0, 0, 1, nearest},
                            {1, 0, -eye.tanLeft, 0},
                            {-1, 0, eye.tanRight, 0},
                            {0, 1, -eye.tanDown, 0},
                            {0, -1, eye.tanUp, 0}};
  bool any = false;
  for (const auto& face : kFaces) {
    Polygon cut[2];
    int at = 0;
    for (int corner : face) cut[at].add(corners[corner]);
    for (const HalfSpace& side : view) {
      keep(cut[at], side, cut[1 - at]);
      at = 1 - at;
    }
    const Polygon& polygon = cut[at];
    for (int i = 0; i < polygon.count; ++i) {
      const Seen& p = polygon.points[i];
      const float x = p.x / p.depth, y = p.y / p.depth;
      if (!any) out = {x, x, y, y, p.depth, p.depth};
      any = true;
      out.left = std::min(out.left, x);
      out.right = std::max(out.right, x);
      out.down = std::min(out.down, y);
      out.up = std::max(out.up, y);
      out.nearest = std::min(out.nearest, p.depth);
      out.farthest = std::max(out.farthest, p.depth);
    }
  }
  return any;
}

}  // namespace

bool seenBounds(const Mat4& toLocal, const ControllerBounds& bounds, const EyeMatrices& eye,
                float nearest, SeenBox& out) {
  const Mat4 toEye = transposedRotation(rotation(eye.orientation));
  const auto seenAt = [&](Vec3 point) {
    const Vec3 seen = transformDir(toEye, transformPoint(toLocal, point) - eye.position);
    return Seen{seen.x, seen.y, -seen.z};
  };
  Seen corners[8];
  bool tooNear = false;
  for (int i = 0; i < 8; ++i) {
    corners[i] = seenAt({i & 1 ? bounds.high.x : bounds.low.x, i & 2 ? bounds.high.y : bounds.low.y,
                         i & 4 ? bounds.high.z : bounds.low.z});
    tooNear = tooNear || corners[i].depth < nearest;
  }
  if (!seenFaces(corners, eye, nearest, out)) return false;
  // Where the box comes nearer than is drawn, the eye may look into it: what
  // it sees of the faces then begins behind what it sees of the inside.
  if (tooNear) out.nearest = nearest;
  // A cut leaves its points on the plane only as nearly as it is computed.
  SeenBox limit{eye.tanLeft, eye.tanRight, eye.tanDown, eye.tanUp, nearest, out.farthest};
  // The sphere is the closer bound where the box's corners stick out of it.
  const Seen middle = seenAt(bounds.centre);
  if (middle.depth - bounds.radius >= nearest) {
    float left, right, down, up;
    seenBetween(middle.x, middle.depth, bounds.radius, left, right);
    seenBetween(middle.y, middle.depth, bounds.radius, down, up);
    limit = {std::max(limit.left, left), std::min(limit.right, right), std::max(limit.down, down),
             std::min(limit.up, up), middle.depth - bounds.radius, middle.depth + bounds.radius};
  }
  out.left = std::max(out.left, limit.left);
  out.right = std::min(out.right, limit.right);
  out.down = std::max(out.down, limit.down);
  out.up = std::min(out.up, limit.up);
  out.nearest = std::max(out.nearest, limit.nearest);
  out.farthest = std::min(out.farthest, limit.farthest);
  return out.right > out.left && out.up > out.down && out.farthest > out.nearest;
}
