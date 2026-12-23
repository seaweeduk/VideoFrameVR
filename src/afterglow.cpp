// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "afterglow.h"

#include "flat_screen.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>

namespace {

struct Rgb {
  float r, g, b;
};

Rgb mix(Rgb a, Rgb b, float t) {
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

void set(float* out, Rgb c, float scale, float w) {
  out[0] = c.r * scale;
  out[1] = c.g * scale;
  out[2] = c.b * scale;
  out[3] = w;
}

// One evening's rose core, linear: rose, magenta and lavender, the horizon
// ahead with the sky and the dome (sRGB) #92 3b 5a, #84 3a 6e and #78 46 82.
constexpr Rgb kRose{0.26497f, 0.02472f, 0.0f};
constexpr Rgb kMagenta{0.21036f, 0.02377f, 0.05280f};
constexpr Rgb kLavender{0.16744f, 0.04271f, 0.12010f};
constexpr Rgb kZenith{0.00110f, 0.00153f, 0.00329f};  // #04 05 0b
constexpr Rgb kDome{0.01928f, 0.01701f, 0.09984f};    // #26 23 59
constexpr Rgb kPool{0.00439f, 0.00439f, 0.00802f};    // #0e 0e 16
// How far each evening drifts toward the magenta and the lavender one, and
// how far the light's bearing swings either way (radians), over these
// periods (seconds). The periods share no factor, so no evening repeats.
constexpr double kMagentaPeriod = 431.0, kLavenderPeriod = 677.0;
constexpr float kSwing = 0.25f, kSmallSwing = 0.12f;
constexpr double kSwingPeriod = 600.0, kSmallSwingPeriod = 347.0;

float wave(double seconds, double period) {
  return static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * seconds / period));
}

// The light's shape (afterglow.vert's `shape`, `profile` and `heights`):
// how fast the core and the dome fall off around the horizon, and 1 / how
// high they reach. The look's own: a core half as bright 25 degrees either
// way and 2.2 degrees up, all of it long tail, mirrored whole in the floor
// at grazing. A picture's: most of the way around, since the screen hides
// its middle; a line under a degree high with a glow over it gone twenty
// degrees up, and no dome; the floor mirrors half of it, so the horizon
// shows as an edge.
constexpr float kOwnShape[4] = {10.0f, 1.5f, 1.0f / 0.14f, 1.0f / 0.0385f};
constexpr float kOwnProfile[4] = {1.0f, 0.0f, 0.0f, 1.0f};
constexpr float kPictureShape[4] = {1.2f, 2.0f, 1.0f / 0.20f, 1.0f / 0.055f};
constexpr float kPictureProfile[4] = {0.0f, 0.20f, 0.14f, 0.5f};
constexpr float kHeights[2] = {1.0f / 0.020f, 1.0f / 0.12f};
// How far from the horizon the line and the glow reach, in the sky and in
// the floor (sines of elevation: afterglow.glsl's kReachUp and kReachDown).
constexpr float kHorizonUp = 0.42f, kHorizonDown = 0.3f;
// How much of the look's own light is left on the horizon before the
// picture's colours are known.
constexpr float kOwnLeft = 0.25f;
// The stars: the brightest's light under a dark picture, and how much of it
// is left under a bright one.
constexpr float kStars = 0.35f, kStarsLit = 0.45f;

// What afterglow.frag draws, but for the eye's place: the core's colours
// left and right of the bearing (0, 1).
struct Light {
  Rgb zenith, core[2], dome, pool;
  float bearing[2] = {0, -1};
  float shape[4] = {}, profile[4] = {};
};

Light mix(const Light& a, const Light& b, float t) {
  Light l;
  l.zenith = mix(a.zenith, b.zenith, t);
  l.pool = mix(a.pool, b.pool, t);
  l.dome = mix(a.dome, b.dome, t);
  for (int s = 0; s < 2; ++s) l.core[s] = mix(a.core[s], b.core[s], t);
  for (int i = 0; i < 4; ++i) l.shape[i] = a.shape[i] + (b.shape[i] - a.shape[i]) * t;
  for (int i = 0; i < 4; ++i) l.profile[i] = a.profile[i] + (b.profile[i] - a.profile[i]) * t;
  // The bearing turns the short way; half way between opposite ones it is
  // the first's.
  const float x = a.bearing[0] + (b.bearing[0] - a.bearing[0]) * t;
  const float z = a.bearing[1] + (b.bearing[1] - a.bearing[1]) * t;
  const float length = std::sqrt(x * x + z * z);
  l.bearing[0] = length > 1e-3f ? x / length : a.bearing[0];
  l.bearing[1] = length > 1e-3f ? z / length : a.bearing[1];
  return l;
}

// The look's own light at `seconds`: one evening's.
Light ownLight(double t) {
  const float magenta = wave(t, kMagentaPeriod), lavender = wave(t, kLavenderPeriod);
  const float bearing = static_cast<float>(kSwing * std::sin(2.0 * kPi * t / kSwingPeriod) +
                                           kSmallSwing * std::sin(2.0 * kPi * t / kSmallSwingPeriod));
  Light l;
  l.zenith = kZenith;
  l.core[0] = l.core[1] = mix(mix(kRose, kMagenta, magenta), kLavender, lavender * (1.0f - magenta));
  l.dome = kDome;
  l.pool = kPool;
  l.bearing[0] = std::sin(bearing);
  l.bearing[1] = -std::cos(bearing);
  std::copy(kOwnShape, kOwnShape + 4, l.shape);
  std::copy(kOwnProfile, kOwnProfile + 4, l.profile);
  return l;
}

// The light with a picture open: on the horizon behind the screen, the
// look's own dimmed until the picture's colours are known, then theirs.
Light pictureLight(const AfterglowScene& scene, const Light& own) {
  const Rgb black{0, 0, 0};
  Light l;
  l.zenith = l.pool = l.dome = black;
  for (int s = 0; s < 2; ++s) {
    const Rgb core{scene.core[s][0], scene.core[s][1], scene.core[s][2]};
    l.core[s] = mix(mix(black, own.core[s], kOwnLeft), mix(black, core, scene.level), scene.picture);
  }
  l.bearing[0] = scene.ahead[0];
  l.bearing[1] = scene.ahead[1];
  std::copy(kPictureShape, kPictureShape + 4, l.shape);
  std::copy(kPictureProfile, kPictureProfile + 4, l.profile);
  return l;
}

Rgb less(Rgb a, Rgb b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }

}  // namespace

AfterglowPush afterglowPush(const AfterglowScene& scene, Vec3 offset, float height) {
  AfterglowPush p{};
  const Light own = ownLight(scene.seconds);
  // All of the room's own light goes with `room`, and the picture's comes.
  const Light l = scene.room >= 1.0f ? own : mix(pictureLight(scene, own), own, scene.room);
  set(p.zenith, l.zenith, 1.0f, height);
  set(p.left, l.core[0], 1.0f, l.bearing[0]);
  set(p.across, less(l.core[1], l.core[0]), 1.0f, l.bearing[1]);
  set(p.dome, l.dome, 1.0f, 0.0f);
  set(p.pool, l.pool, 1.0f, l.pool.r + l.pool.g + l.pool.b > 0.0f ? 1.0f : 0.0f);
  p.person[0] = offset.x;
  p.person[1] = offset.z;
  std::copy(l.shape, l.shape + 4, p.shape);
  std::copy(l.profile, l.profile + 4, p.profile);
  p.heights[0] = kHeights[0];
  p.heights[1] = kHeights[1];
  return p;
}

bool afterglowHorizonOnly(const AfterglowScene& scene) { return scene.room <= 0.0f; }

AfterglowBand afterglowHorizonBand(Quat orientation, float height, const float tangents[4]) {
  // The view as kCells x kCells cells: those with a corner's elevation in
  // reach, or with corners on both sides of it, and one more cell around
  // them, since the horizon bends inside a cell.
  constexpr int kCells = 32;
  const Mat4 turn = rotation(orientation);
  const float down = height > 0 ? kHorizonDown : kHorizonUp;
  float sine[kCells + 1][kCells + 1];
  for (int j = 0; j <= kCells; ++j) {
    for (int i = 0; i <= kCells; ++i) {
      // background.vert's ray through this place, and how steeply it rises.
      const float x = tangents[0] + (tangents[1] - tangents[0]) * i / kCells;
      const float y = tangents[3] + (tangents[2] - tangents[3]) * j / kCells;
      sine[j][i] = (turn.m[1] * x + turn.m[5] * y - turn.m[9]) / std::sqrt(x * x + y * y + 1.0f);
    }
  }
  int left = kCells, top = kCells, right = -1, bottom = -1;
  for (int j = 0; j < kCells; ++j) {
    for (int i = 0; i < kCells; ++i) {
      const float corners[4] = {sine[j][i], sine[j][i + 1], sine[j + 1][i], sine[j + 1][i + 1]};
      if (*std::max_element(corners, corners + 4) < -down || *std::min_element(corners, corners + 4) > kHorizonUp)
        continue;
      left = std::min(left, i);
      right = std::max(right, i);
      top = std::min(top, j);
      bottom = std::max(bottom, j);
    }
  }
  if (right < left) return {};
  const float cell = 1.0f / kCells;
  return {std::max(left - 1, 0) * cell, std::max(top - 1, 0) * cell, std::min(right + 2, kCells) * cell,
          std::min(bottom + 2, kCells) * cell};
}

AfterglowStarsPush afterglowStarsPush(const AfterglowScene& scene, bool& shown) {
  // They come out as the room's own light goes, and more of them show under
  // a dark picture, as eyes used to the dark see more.
  const float out = (1.0f - scene.room) * (1.0f - scene.room);
  const float lit = scene.picture * std::clamp((scene.level - 0.15f) / 0.85f, 0.0f, 1.0f);
  const float light = kStars * out * (1.0f - (1.0f - kStarsLit) * lit);
  shown = light > 0.002f;
  return {{light, light, light, 0.0f}};
}

AfterglowLightPush afterglowLightPush(float floorY, const ScreenSurface& screen, float strength) {
  AfterglowLightPush p{};
  const Mat4& pose = screen.pose();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.pose[r][c] = pose.m[c * 4 + r];
  p.size[0] = screen.width();
  p.size[1] = screen.height();
  p.size[2] = screen.distance();
  p.size[3] = screen.radius();
  p.light[0] = strength;
  // A screen whose lower edge is below the floor stands on a floor of its
  // own, as far as its light goes.
  p.light[1] = screen.reflectionFloor(floorY);
  return p;
}
