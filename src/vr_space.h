// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "curved_panel.h"
#include "xmath.h"

#include <array>

class Menu;

// Geometry in the room: angles, poses, and where the menu panels float.

constexpr float kPi = 3.14159265f;

// An angle brought into -pi..pi.
float wrapAngle(float a);
// The horizontal direction a heading (yaw) looks along.
Vec3 forwardFromYaw(float yaw);
// The frame things are placed in front of: the head's heading.
Mat4 headFrame(Quat headOrientation);
// The frame the menu opens in: the head's heading and pitch, and with `tilt`
// (Settings::menuTilt) its roll too, so the menu is level with the eyes;
// else upright (uprightFor).
Mat4 menuFrame(Quat headOrientation, bool tilt);
// Which way is up for something placed in this direction from the viewer (or
// facing back along it): the room's up, and near straight up or down, where
// that would spin it or turn it upside down, the viewer's own, `headUp`.
Vec3 uprightFor(Vec3 direction, Vec3 headUp);
// A tracked pose as a matrix, and its inverse.
Mat4 poseMatrix(Vec3 position, Quat orientation);
Mat4 poseInverse(Vec3 position, Quat orientation);
// Rotation whose +Z axis points along `z` and whose Y axis is as close to
// `up` as possible. False if `z` points (nearly) straight along `up`.
bool facingBasis(Vec3 z, Vec3 up, Mat4& out);

// How much smaller (and nearer) or larger (and farther) the menu is than at
// menu_geometry::kDistance: at `distance` meters (0: kDistance), or for a
// picture looked at `lookedAt` meters away (0 = not known), a little in front
// of it, never farther than `distance` nor nearer than `nearest`. Scaled about
// the eyes, it looks just as big.
float menuScale(float lookedAt, float nearest, float distance);

// Where the menu lies when it opens, seen from the eyes in head axes (-z
// ahead, unit vectors): four points along the playback strip and a 4 x 3
// grid on the curved page above it. Both use the same opening distance.
// Scaling the menu about the eyes (menuScale) leaves them where they are.
const std::array<Vec3, 16>& menuProbeDirections();

// The menu: the playback strip in front of the user when the menu opens,
// and the browser page above it, both on one
// cylinder around where the eyes were (see menu_geometry.h).
struct MenuPanels {
  bool open = false;
  Vec3 anchor;       // the cylinder's axis at eye level (tilted with the menu)
  Mat4 orientation;  // Y along the axis, -Z straight ahead
  float scale = 1.0f;  // all of it about the eyes where it was placed (menuScale)
  // Meters to the nearest thing the depth estimator found behind where the
  // menu would be (else to the focus's target); 0 = none. These three set
  // each frame by MenuDepth.
  float lookedAt = 0;
  float nearest = 0;   // meters: the menu comes no nearer
  float distance = 0;  // meters it opens at (0: menu_geometry::kDistance)

  // In front of the eyes, aligned with `frame` (see menuFrame), as near as
  // lookedAt has it (menuScale).
  void placeInFrontOf(Vec3 headPosition, const Mat4& frame);
  // The surface straight ahead at eye level.
  Vec3 front() const;
  // How much fit() would rescale the menu, 1 for not at all: once the
  // distance or nearest it was placed with changed, or once it is at video
  // depth and that depth no longer counts (!keepDepth: the video closed, or
  // placing in front of 3D video was turned off).
  float fitScale(Vec3 headPosition, bool keepDepth) const;
  // Rescale around the viewer to that, keeping the same direction and apparent size.
  void fit(Vec3 headPosition, bool keepDepth);
  // Puts the front at `point`, facing `headPosition` with no roll about `up`.
  void moveFront(Vec3 point, Vec3 headPosition, Vec3 up);
  // Where a menu panel (PanelId) is, with the rows it shows now.
  CurvedPanel panel(const Menu& menu, int id) const;

 private:
  bool atVideoDepth = false;
  // What placeInFrontOf() last used (fit() takes on new settings).
  float placedLookedAt = 0, placedNearest = 0, placedDistance = 0;
};

// The menu panel (PanelId) a ray hits first, -1 if none; u/v in its
// texture (v = 0 at the top) and the distance along the ray.
int menuHitTest(const MenuPanels& panel, const Menu& menu, Vec3 origin, Vec3 dir, float& u,
                float& v, float& distance);
