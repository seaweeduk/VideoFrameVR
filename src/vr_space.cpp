// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "vr_space.h"

#include "menu.h"
#include "menu_geometry.h"

#include <algorithm>
#include <cmath>

namespace mg = menu_geometry;

namespace {
// How far up or down (as the sine of the angle) the room's up starts to give
// way to the viewer's, and where only theirs counts.
constexpr float kRoomUpTo = 0.9063f, kViewerUpFrom = 0.9659f;  // 65° and 75°
}  // namespace

float wrapAngle(float a) {
  while (a > kPi) a -= 2 * kPi;
  while (a < -kPi) a += 2 * kPi;
  return a;
}

Vec3 forwardFromYaw(float yaw) { return {-std::sin(yaw), 0.0f, -std::cos(yaw)}; }

Mat4 headFrame(Quat headOrientation) { return rotationY(yawFromQuat(headOrientation)); }

Mat4 menuFrame(Quat headOrientation, bool tilt) {
  // The head's heading, pitch and roll: the menu opens level with the eyes.
  if (tilt) return rotation(headOrientation);
  // Keep the head's pitch, take out its roll.
  const Mat4 head = rotation(headOrientation);
  const Vec3 back = transformDir(head, {0.0f, 0.0f, 1.0f});
  Mat4 frame;
  if (facingBasis(back, uprightFor(back, transformDir(head, {0.0f, 1.0f, 0.0f})), frame)) return frame;
  return head;
}

Vec3 uprightFor(Vec3 direction, Vec3 headUp) {
  const float steep = std::abs(normalize(direction).y);
  const float viewers = std::clamp((steep - kRoomUpTo) / (kViewerUpFrom - kRoomUpTo), 0.0f, 1.0f);
  return Vec3{0.0f, 1.0f, 0.0f} * (1.0f - viewers) + headUp * viewers;
}

Mat4 poseMatrix(Vec3 position, Quat orientation) {
  return translation(position) * rotation(orientation);
}

Mat4 poseInverse(Vec3 position, Quat orientation) {
  return transposedRotation(rotation(orientation)) * translation(position * -1.0f);
}

bool facingBasis(Vec3 z, Vec3 up, Mat4& out) {
  const Vec3 x = cross(up, z);
  if (length(x) < 1e-3f) return false;
  const Vec3 xn = normalize(x), y = cross(z, xn);
  out = Mat4();
  out.m[0] = xn.x, out.m[1] = xn.y, out.m[2] = xn.z;
  out.m[4] = y.x, out.m[5] = y.y, out.m[6] = y.z;
  out.m[8] = z.x, out.m[9] = z.y, out.m[10] = z.z;
  return true;
}

bool CurvedPanel::hit(Vec3 origin, Vec3 dir, float& u, float& v, float& distance) const {
  const Mat4 toLocal = transposedRotation(orientation);
  const Vec3 o = transformDir(toLocal, origin - axis) * (1.0f / scale);
  const Vec3 d = transformDir(toLocal, dir);
  // Where the ray meets the cylinder: |o + d t| = radius, ignoring y.
  const float a = d.x * d.x + d.z * d.z;
  const float b = 2 * (o.x * d.x + o.z * d.z);
  const float c = o.x * o.x + o.z * o.z - radius * radius;
  const float disc = b * b - 4 * a * c;
  if (a < 1e-8f || disc < 0) return false;
  for (const float t : {(-b - std::sqrt(disc)) / (2 * a), (-b + std::sqrt(disc)) / (2 * a)}) {
    if (t <= 0) continue;
    const Vec3 p = o + d * t;
    if (p.x * d.x + p.z * d.z <= 0) continue;  // the panel's back, seen from outside
    const float s = std::atan2(p.x, -p.z) * radius;
    const float pu = (s - left) / (right - left), pv = (top - p.y) / (top - bottom);
    if (pu < u0 || pu > u1 || pv < v0 || pv > v1) continue;
    u = pu;
    v = pv;
    distance = t * scale;  // d is not scaled: t is along the ray in local units
    return true;
  }
  return false;
}

float menuScale(float lookedAt, float nearest, float distance) {
  const float most = distance > 0 ? distance : mg::kDistance;
  if (!(lookedAt > 0)) return most / mg::kDistance;
  const float least = std::min(nearest, most);
  return std::clamp(lookedAt * mg::kInFrontOfLooked, least, most) / mg::kDistance;
}

const std::array<Vec3, 16>& menuProbeDirections() {
  static const auto directions = [] {
    constexpr int columns = 4, pageRows = 3;
    constexpr float ppm = mg::kPixelsPerMeter;
    const float stripHeight = kStripBodyHeight / ppm;
    const float pageBottom = mg::kStripBottom + stripHeight + mg::kPageGap;
    auto ray = [](float arc, float y) {
      const float angle = arc / mg::kRadius;
      return normalize(Vec3{mg::kRadius * std::sin(angle), y, mg::kAxisBehind - mg::kRadius * std::cos(angle)});
    };
    std::array<Vec3, columns * (1 + pageRows)> rays;
    for (int col = 0; col < columns; ++col) {
      const float u = (col + 0.5f) / columns;
      rays[col] = ray((u - 0.5f) * kMainWidth / ppm, mg::kStripBottom + 0.5f * stripHeight);
      const float arc = (u * kBrowserWidth - kPageCenterX) / ppm;
      for (int row = 0; row < pageRows; ++row) {
        const float v = (row + 0.5f) / pageRows;
        rays[(row + 1) * columns + col] = ray(arc, pageBottom + v * kBrowserHeight / ppm);
      }
    }
    return rays;
  }();
  return directions;
}

void MenuPanels::placeInFrontOf(Vec3 headPosition, const Mat4& frame) {
  scale = menuScale(lookedAt, nearest, distance);
  atVideoDepth = scale < menuScale(0, nearest, distance);
  placedLookedAt = lookedAt;
  placedNearest = nearest;
  placedDistance = distance;
  anchor = headPosition + transformDir(frame, {0.0f, 0.0f, mg::kAxisBehind * scale});
  orientation = frame;
}

Vec3 MenuPanels::front() const {
  return anchor + transformDir(orientation, {0.0f, 0.0f, -mg::kRadius * scale});
}

float MenuPanels::fitScale(Vec3 headPosition, bool keepDepth) const {
  const bool changed = nearest != placedNearest || distance != placedDistance;
  if (!changed && (keepDepth || !atVideoDepth)) return 1.0f;
  const float target = menuScale(keepDepth ? placedLookedAt : 0, nearest, distance) * mg::kDistance;
  const float current = length(front() - headPosition);
  // Skip tiny adjustments and avoid rescaling from right at the panel.
  if (!(current > 0.05f && std::abs(target - current) > 0.01f)) return 1.0f;
  return target / current;
}

void MenuPanels::fit(Vec3 headPosition, bool keepDepth) {
  const float factor = fitScale(headPosition, keepDepth);
  if (!keepDepth) placedLookedAt = 0;
  placedNearest = nearest;
  placedDistance = distance;
  atVideoDepth = menuScale(placedLookedAt, nearest, distance) < menuScale(0, nearest, distance);
  if (factor == 1.0f) return;
  anchor = headPosition + (anchor - headPosition) * factor;
  scale *= factor;
}

void MenuPanels::moveFront(Vec3 point, Vec3 headPosition, Vec3 up) {
  const Vec3 toHead = headPosition - point;
  Mat4 basis;
  if (!facingBasis(normalize(toHead), up, basis)) return;
  orientation = basis;
  anchor = point + transformDir(basis, {0.0f, 0.0f, mg::kRadius * scale});
  atVideoDepth = false;
  placedLookedAt = 0;  // put where the user wanted
}

CurvedPanel MenuPanels::panel(const Menu& menu, int id) const {
  constexpr float ppm = mg::kPixelsPerMeter;
  CurvedPanel p;
  p.axis = anchor;
  p.orientation = orientation;
  p.radius = mg::kRadius - mg::kLayerStep;  // the strip lies on the page
  p.pixelScale = mg::kRasterScale;
  p.scale = scale;
  // The strip's body (below its room for open lists) ends at kStripBottom.
  const float bodyTop = mg::kStripBottom + kStripBodyHeight / ppm;
  const float stripTop = bodyTop + kStripBodyY / ppm;
  float width = 0, height = 0;
  if (id == kMain) {
    width = kMainWidth / ppm;
    height = kMainHeight / ppm;
    p.left = -width / 2;
    p.top = stripTop;
  } else if (id == kSetup) {
    // Its top 38 cm above the eyes; 16 cm higher while the keyboard is up
    // (under it, shown only then).
    width = kSetupWidth / ppm;
    height = (kSetupHeight + kSetupKeyboardHeight) / ppm;
    p.radius = mg::kRadius;
    p.left = -width / 2;
    p.top = menu.setupKeyboardShown() ? 0.542f : 0.382f;
  } else {
    width = kBrowserWidth / ppm;
    height = kBrowserHeight / ppm;
    p.radius = mg::kRadius;
    p.left = -kPageCenterX / ppm;  // the central page is straight ahead
    p.top = bodyTop + mg::kPageGap + height;
  }
  p.right = p.left + width;
  p.bottom = p.top - height;
  int first = 0, end = 0;
  menu.shownRows(id, first, end);
  p.v0 = first / (height * ppm);
  p.v1 = end / (height * ppm);
  menu.shownColumns(id, first, end);
  p.u0 = first / (width * ppm);
  p.u1 = end / (width * ppm);
  return p;
}

int menuHitTest(const MenuPanels& panel, const Menu& menu, Vec3 origin, Vec3 dir, float& u,
                float& v, float& distance) {
  if (!panel.open) return -1;
  int hit = -1;
  for (const PanelId id : {kMain, kBrowser, kSetup}) {
    float pu, pv, d;
    if (menu.panelShown(id) && panel.panel(menu, id).hit(origin, dir, pu, pv, d) &&
        (hit < 0 || d < distance)) {
      hit = id;
      u = pu, v = pv, distance = d;
    }
  }
  return hit;
}
