// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "horizon_colour.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr int kHalf = HorizonColour::kSize / 2;
static_assert(kHalf == RoomColour::kSize, "RoomColour reads 64 x 64");
// How long the colours and their level take to come within 1/e of a new
// pick (seconds), and how long the first ones take to come in.
constexpr double kFollow = 0.3, kLevelFollow = 1.5, kIn = 1.0;
// The luminance the picks are brought toward, and by how much (0: left as
// they are, 1: all alike).
constexpr float kLuminance = 0.25f, kEven = 0.5f;
// The level under a black picture, and the picture's mean light from which
// it is 1. Below kBlack the picture has no colours worth picking.
constexpr float kFloor = 0.15f, kFull = 0.08f, kBlack = 0.0015f;

float linear(float encoded) {
  return encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
}

// How colourful a pick is shown: its saturation s as kColourMin + kColour s.
constexpr float kColourMin = 0.1f, kColour = 0.9f;

// The colour of hue h (degrees) and saturation s at half lightness, as
// light: linear, nearer kLuminance.
void light(float h, float s, float* out) {
  h = std::fmod(h + 360.0f, 360.0f) / 60.0f;
  const float high = 0.5f + 0.5f * s, low = 0.5f - 0.5f * s;
  const float between = low + (high - low) * (1.0f - std::abs(std::fmod(h, 2.0f) - 1.0f));
  const int sector = static_cast<int>(h) % 6;
  const float encoded[6][3] = {{high, between, low}, {between, high, low}, {low, high, between},
                               {low, between, high}, {between, low, high}, {high, low, between}};
  float rgb[3];
  for (int c = 0; c < 3; ++c) rgb[c] = linear(encoded[sector][c]);
  const float luminance = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
  const float scale = std::pow(kLuminance / std::max(luminance, 0.02f), kEven);
  for (int c = 0; c < 3; ++c) out[c] = rgb[c] * scale;
}

// A pick (encoded, at half lightness) as light.
void shape(const float* pick, float* colour) {
  const float high = std::max({pick[0], pick[1], pick[2]}), low = std::min({pick[0], pick[1], pick[2]});
  const float chroma = high - low;
  float h = 0;
  if (chroma > 1e-4f) {
    h = high == pick[0]   ? (pick[1] - pick[2]) / chroma
        : high == pick[1] ? (pick[2] - pick[0]) / chroma + 2.0f
                          : (pick[0] - pick[1]) / chroma + 4.0f;
    h = std::fmod(h * 60.0f + 360.0f, 360.0f);
  }
  light(h, chroma > 1e-4f ? std::min(kColourMin + kColour * chroma, 1.0f) : 0.0f, colour);
}

}  // namespace

void HorizonColour::analyse(const ImageReadback::Pixels& capture) {
  static const struct Table {
    float value[256];
    Table() {
      for (int i = 0; i < 256; ++i) value[i] = linear(static_cast<float>(i) / 255.0f);
    }
  } table;
  // Each four texels as one, for RoomColour, and their mean light.
  uint8_t small[kHalf * kHalf * 4];
  double light = 0;
  const int green = 1, red = capture.bgr ? 2 : 0, blue = capture.bgr ? 0 : 2;
  for (int y = 0; y < kHalf; ++y) {
    const uint8_t* above = capture.pixels + (2 * y) * capture.stride;
    const uint8_t* below = above + capture.stride;
    uint8_t* out = small + y * kHalf * 4;
    for (int x = 0; x < kHalf; ++x, above += 8, below += 8, out += 4) {
      for (int c = 0; c < 4; ++c)
        out[c] = static_cast<uint8_t>((above[c] + above[c + 4] + below[c] + below[c + 4] + 2) / 4);
      light += 0.2126f * table.value[out[red]] + 0.7152f * table.value[out[green]] +
               0.0722f * table.value[out[blue]];
    }
  }
  light_ = static_cast<float>(light / (kHalf * kHalf));
  if (light_ < kBlack) return;
  sides_.analyse(small, kHalf * 4, capture.bgr);
}

void HorizonColour::step(double now, double shownSince) {
  sides_.step(now);
  if (!sides_.valid()) {
    if (light_ >= 0) since_ = now;  // a picture without colours to pick
    return;
  }
  float picks[2][3];
  shape(sides_.colour(0), picks[0]);
  shape(sides_.colour(1), picks[1]);
  const float level = kFloor + (1.0f - kFloor) * std::min(light_ / kFull, 1.0f);
  if (phase_ == Phase::None) {
    phase_ = Phase::Shown;
    since_ = std::max(since_, shownSince);
    at_ = now;
    for (int s = 0; s < 2; ++s) std::copy(picks[s], picks[s] + 3, colours_[s]);
    level_ = level;
  }
  const double elapsed = std::max(0.0, now - at_);
  at_ = now;
  const float k = static_cast<float>(1.0 - std::exp(-elapsed / kFollow));
  for (int s = 0; s < 2; ++s)
    for (int c = 0; c < 3; ++c) colours_[s][c] += (picks[s][c] - colours_[s][c]) * k;
  level_ += (level - level_) * static_cast<float>(1.0 - std::exp(-elapsed / kLevelFollow));
  const float f = static_cast<float>(std::clamp((now - since_) / kIn, 0.0, 1.0));
  shown_ = f * f * (3.0f - 2.0f * f);
}

void HorizonColour::reset() { *this = HorizonColour{}; }
