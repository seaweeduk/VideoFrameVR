// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "value_ranges.h"
#include "xmath.h"

#include <array>
#include <vector>

// The flat projection's virtual screen: where it is, how big and how bent.

// Screen distance, height (its size), elevation and curve, with their
// defaults and limits. The width follows from the picture's shape.
struct ScreenSize {
  static constexpr float kMinDistance = value_range::kMinScreenDistance,
                         kMaxDistance = value_range::kMaxScreenDistance;  // meters
  static constexpr float kMinHeight = value_range::kMinScreenHeight,
                         kMaxHeight = value_range::kMaxScreenHeight;  // meters
  static constexpr float kMaxCurve = value_range::kMaxScreenCurve;
  static constexpr float kMaxElevation = value_range::kMaxScreenElevation;  // meters, either way

  float distance = 3.0f;  // meters from the viewer to the screen's centre, ahead
  float height = 3.0f;    // meters
  // Meters the screen is moved up (down if negative) in its own plane, so
  // its centre is that far above the viewer's eyes when it is upright.
  float elevation = 0.0f;
  // 0 = flat; 1 = bent around the viewer, so every column is equally far.
  // In between, the bend's radius is distance / curve.
  float curve = 1.0f;

  ScreenSize clamped() const;
  bool operator==(const ScreenSize& o) const {
    return distance == o.distance && height == o.height && elevation == o.elevation &&
           curve == o.curve;
  }
  bool operator!=(const ScreenSize& o) const { return !(*this == o); }
};

// Where the screen sits: in front of the anchor, facing it.
struct ScreenPlacement {
  Vec3 anchorPosition;  // head at recenter, or the room's first seat
  // Head heading at the last recenter.
  Mat4 anchorRotation;
  float turn = 0.0f;  // extra turn about the anchor's up axis (stick turning)
  ScreenSize size;
  float zoom = 1.0f;  // 180°/360° video: magnification of the view
  float mountWidth = 0;  // positive: fit the visible picture inside this width and size.height

  // Where "front" and "up" of the video are.
  Mat4 rotation() const { return anchorRotation * rotationY(turn); }
  // The flat screen's frame: the anchor's, raised by the elevation. The
  // screen's centre is at (0, 0, -distance) in it.
  Mat4 pose() const {
    return translation(anchorPosition) * rotation() * translation({0.0f, size.elevation, 0.0f});
  }
};

struct ShownPart;

// The screen's surface as drawn for a picture `shown.aspect` times as wide as
// high: the shape shaders/screen.vert gives it, for drawing it,
// pointing at it and placing things on it. Places on it are x meters right
// of its centre along the surface (around the bend when curved) and y
// meters up.
class ScreenSurface {
 public:
  // A curved screen wraps at most this far around either side of its
  // centre (radians); a larger one is drawn smaller, keeping its shape.
  static constexpr float kMaxHalfArc = 2.6f;

  ScreenSurface(const ScreenPlacement& placement, const ShownPart& shown);
  // Its centred part, without this share of its width at each side and of
  // its height at the top and bottom: the same places, a smaller rectangle.
  ScreenSurface cut(float hiddenX, float hiddenY) const;

  float width() const { return width_; }
  float height() const { return height_; }
  float distance() const { return distance_; }
  float radius() const { return radius_; }  // of the bend; 0 = flat
  const Mat4& pose() const { return pose_; }

  // The world point at x, y.
  Vec3 point(float x, float y) const;
  float reflectionFloor(float floorY) const;
  // Where a ray from `origin` along `dir` meets the surface, extended past
  // its edges (x within kMaxHalfArc when curved); false if it doesn't, in
  // front of the origin.
  bool hit(Vec3 origin, Vec3 dir, float& x, float& y) const;

 private:
  Mat4 pose_, inverse_;
  float width_ = 0, height_ = 0, distance_ = 0, radius_ = 0;
};

// What of the picture the flat screen shows. FrameLoop::choosePicture works
// it out, and all that is drawn on the screen or points at it takes it from
// there, so that they agree.
struct ShownPart {
  float aspect = 16.0f / 9.0f;  // one eye's whole picture, width / height
  // Hidden of the picture (picture_bars.h): this share of its width at each
  // side, of its height at the top and at the bottom.
  float hiddenX = 0.0f, hiddenY = 0.0f;
  bool operator==(const ShownPart& o) const {
    return aspect == o.aspect && hiddenX == o.hiddenX && hiddenY == o.hiddenY;
  }
};

// The open picture's screen surface: its shown part's, on `placement`.
ScreenSurface shownSurface(const ScreenPlacement& placement, const ShownPart& shown);
// ... and its whole video frame's, hidden parts and all: for what sits in
// the video frame as it is (a disc's picture subtitles).
ScreenSurface wholeSurface(const ScreenPlacement& placement, const ShownPart& shown);

// A corner of the screen, by the sides it is on: +1 = right or top, -1 =
// left or bottom; 0, 0 = none.
struct ScreenCorner {
  int sx = 0, sy = 0;
  bool valid() const { return sx != 0; }
};

// The corner whose handle a place on the surface is on or near enough to
// take hold of; none if it is on no corner.
ScreenCorner cornerAt(const ScreenSurface& surface, float x, float y);

// A flat quad given by its corners in triangle strip order.
using Quad = std::array<Vec3, 4>;

// The handle that shows on a corner while it can be dragged: an L along the
// two edges, just outside the picture.
std::vector<Quad> cornerHandle(const ScreenSurface& surface, ScreenCorner corner);
