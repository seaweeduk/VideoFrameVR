// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "room_lights.h"

#include "picture_glow.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr float kWhite = 0.18f;

// Linear light of each sRGB level, on the scale of its square.
const std::array<uint16_t, 256> kLinear = [] {
  std::array<uint16_t, 256> table;
  for (int i = 0; i < 256; ++i) {
    const float v = i / 255.f;
    table[i] = std::lround(65025 * (v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f)));
  }
  return table;
}();
}

float RoomLightPush::raised() const { return std::clamp((house - kDarkHouse) / (1 - kDarkHouse), 0.f, 1.f); }

// The unused fourth components of the end zones drive two light circuits.
// By default the second one is always on. In a staged room, spots go
// down first and the low lights linger, leaving a little path light.
void RoomLightPush::setCircuits(bool staged) {
  float spots = house, accents = 1;
  if (staged) {
    const float t = raised();
    spots = kDarkHouse + (1 - kDarkHouse) * t * t;
    constexpr float path = 0.0275f;
    accents = path + (1 - path) * t * (2 - t);
  }
  zones[0][3][3] = 2 * spots;
  zones[1][3][3] = accents;
}

// Let a bright picture fill a large auditorium, but keep dark shots and
// small highlights at their original level. Use one gain for the whole
// mount so colours, direction and the contribution of black bars survive.
void RoomLightPush::boostBrightScenes(float most) {
  float sum = 0;
  for (const auto& row : zones)
    for (const auto& zone : row) sum += zone[0] + zone[1] + zone[2];
  const float level = sum / (24 * kWhite);
  if (level <= 0.08f) return;
  const float t = std::min((level - 0.08f) / 0.57f, 1.f);
  const float gain = 1 + (most - 1) * t * t * (3 - 2 * t);
  for (auto& row : zones)
    for (auto& zone : row)
      for (int c = 0; c < 3; ++c) zone[c] *= gain;
}

void RoomLights::change(Mode mode, double now) {
  changed_ = now;
  from_ = light_.house;
  switch (mode) {
    case Mode::House:
      target_ = {};  // no more screen light
      for (auto& s : sources_) s = {};
      sampled_ = 0;
      letterboxRow_ = 0;
      duration_ = 2.0;
      break;
    case Mode::Playing:
      target_.house = RoomLightPush::kDarkHouse;
      // Without an opening cue the film already shows. Resume keeps its
      // gentler transition, with the film already moving.
      duration_ = mode_ == Mode::House ? 0 : 1.0 + 3.0 * from_;
      break;
    case Mode::Paused:
      // Pausing early in the fade shouldn't turn the lights down further.
      target_.house = RoomLightPush::kPausedHouse;
      if (mode_ == Mode::Playing) target_.house = std::max(from_, target_.house);
      duration_ = 1.5;
      break;
  }
  mode_ = mode;
}

// Fit two overlapping patches to the bright parts of the film. A soft split
// lets a light cross the middle without jumping from one patch to the other.
void RoomLights::Reflection::add(const uint8_t* p, float area, float peak, float u, float v) {
  for (int c = 0; c < 3; ++c) energy[c] += area * (p[c] * p[c]);
  const float weight = area * peak * peak;
  mass += weight;
  x += weight * u;
  y += weight * v;
  xx += weight * u * u;
  yy += weight * v * v;
}

// Filter the moments, not the location. A cut between two bright objects
// briefly broadens the reflection instead of dragging a point across the room.
void RoomLights::Reflection::follow(const Reflection& t, float amount, RoomLightPush& out, int i) {
  mass += (t.mass - mass) * amount;
  x += (t.x - x) * amount;
  y += (t.y - y) * amount;
  xx += (t.xx - xx) * amount;
  yy += (t.yy - yy) * amount;
  const float inv = 1.f / std::max(mass, 0.000001f);
  float* shape = out.shape[i];
  shape[0] = x * inv;
  shape[1] = y * inv;
  // Keep the source independent of the finish. Each receiver adds its
  // own blur and spreads this energy over the resulting footprint.
  shape[2] = std::max(0.f, xx * inv - shape[0] * shape[0]);
  shape[3] = std::max(0.f, yy * inv - shape[1] * shape[1]);
  for (int c = 0; c < 3; ++c) {
    energy[c] += (t.energy[c] - energy[c]) * amount;
    out.zones[i][c][3] = energy[c] * (kWhite / 6.2831853f);
  }
}

// Average light, not dominant hues: a white picture lights the room and
// black gives none. As on the controllers, approximate linear by squaring;
// `exact` is closer.
void RoomLights::sample(const ImageReadback::Pixels& capture, float relativeAspect, bool exact) {
  sampled_ = capture.serial;
  constexpr int size = PictureGlow::kRoomSize;
  constexpr int width = size / 4, height = size / 2;
  // The capture fills the square. Fit it back into the fixed mount before
  // averaging. The two rows always split at the centre, even with top and
  // bottom bars. Side bars can leave entire outer columns unlit.
  const float fraction = std::min(1.f, relativeAspect);
  const float vertical = 1 / std::max(1.f, relativeAspect);
  const float area = fraction * vertical;
  const float scale = area * (kWhite / (width * height * 255.f * 255.f));
  const auto edge = [fraction](int i) {
    const float x = 0.5f + (i * 0.25f - 0.5f) / std::max(fraction, 0.001f);
    return static_cast<int>(std::lround(size * std::clamp(x, 0.f, 1.f)));
  };
  int lit[size] = {};
  for (auto& s : sources_) s = {};
  const float cell = area / (size * size * 255.f * 255.f);
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 4; ++col) {
      uint32_t sum[3] = {};
      const int first = edge(col), last = edge(col + 1);
      for (int y = row * height; y < (row + 1) * height; ++y) {
        const float v = (.5f - (y + .5f) / size) * vertical;
        const uint8_t* p = capture.pixels + y * capture.stride + first * 4;
        for (int x = first; x < last; ++x, p += 4) {
          // Make up for the capture's darker edge.
          const int faded = (x == 0 || x == size - 1) + (y == 0 || y == size - 1);
          for (int c = 0; c < 3; ++c) sum[c] += exact ? kLinear[p[c]] << faded : p[c] * p[c];
          const int peak = std::max({p[0], p[1], p[2]});
          lit[y] += peak > 12;
          const float u = ((x + .5f) / size - .5f) * fraction;
          const float right = std::clamp(.5f + 4 * u, 0.f, 1.f);
          if (right < 1) sources_[0].add(p, cell * (1 - right), peak, u, v);
          if (right > 0) sources_[1].add(p, cell * right, peak, u, v);
        }
      }
      for (int c = 0; c < 3; ++c)
        target_.zones[row][col][c] = sum[capture.bgr ? 2 - c : c] * scale;
    }
  }
  if (capture.bgr) {
    for (auto& s : sources_) std::swap(s.energy[0], s.energy[2]);
  }
  // The samples are staggered inside their cells. The two edges can land
  // in neighbouring rows. Keep the last hint through dark shots or text
  // in one bar. A bright picture reaching both ends clears it.
  int top = 0, bottom = 0;
  while (top < height && lit[top] < 2) ++top;
  while (bottom < height && lit[size - 1 - bottom] < 2) ++bottom;
  if (std::max(top, bottom) < height && std::abs(top - bottom) <= 1)
    letterboxRow_ = std::min(top, bottom);
}

void RoomLights::update(Mode mode, double now, const ImageReadback::Pixels& capture, float relativeAspect,
                        double leadInRemaining, bool exact) {
  if (mode != mode_) change(mode, now);
  const bool opening = mode == Mode::Playing && leadInRemaining > 0;
  if (opening || light_.house != target_.house) {
    // Use the player's clock through the opening, including while it's
    // waiting for the first room frame. Ease the dimmer in brightness
    // rather than power so the last bit of light doesn't drop abruptly.
    const double progress = opening ? (kLeadIn - leadInRemaining - kHold) / kFade
                            : duration_ > 0 ? (now - changed_) / duration_ : 1;
    const float t = static_cast<float>(std::clamp(progress, 0.0, 1.0));
    float f = t * t * (3 - 2 * t);
    if (opening) f = 1 - (1 - f) * (1 - f);
    light_.house = from_ * (1 - f) + target_.house * f;
  }
  if (mode == Mode::House && light_.house == 1) {
    light_ = {};
    for (auto& r : reflections_) r = {};
    return;
  }
  if (mode != Mode::House && !capture.pixels) {
    // Peek discards the capture. Let the old picture's spill fade while
    // the room is hidden, without bringing up the house lights.
    for (auto& row : target_.zones)
      for (auto& zone : row) std::fill_n(zone, 3, 0.f);
    for (auto& s : sources_) s = {};
    sampled_ = 0;
  } else if (mode != Mode::House && capture.serial != sampled_) {
    sample(capture, relativeAspect, exact);
  }
  // A single 24 fps picture brings the light up about 70%. Let it fall
  // more slowly so rapid cuts don't flicker, but lose 99% in 350 ms.
  const double dt = std::clamp(now - stepped_, 0.0, 0.1);
  const float rise = static_cast<float>(-std::expm1(-dt / 0.035));
  const float fall = static_cast<float>(-std::expm1(-dt / 0.075));
  stepped_ = now;
  for (int i = 0; i < 2; ++i)
    reflections_[i].follow(sources_[i], sources_[i].mass > reflections_[i].mass ? rise : fall, light_, i);
  for (int row = 0; row < 2; ++row)
    for (int col = 0; col < 4; ++col)
      for (int c = 0; c < 3; ++c) {
        float& value = light_.zones[row][col][c];
        const float target = target_.zones[row][col][c];
        value += (target - value) * (target > value ? rise : fall);
        if (std::abs(target - value) < 0.00001f) value = target;
      }
}
