// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "hdr_picture.h"

#include "hdr_peak.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace {

using Rgb = std::array<float, 3>;

float brightest(const Rgb& c) { return std::max({c[0], c[1], c[2]}); }

// A 10-bit signal's light in reference whites: PQ's, or HLG's scene light
// (hlgToLinear(), before its OOTF).
using Light = std::array<float, 1024>;

Light pqLights() {
  Light light;
  for (size_t i = 0; i < light.size(); ++i) light[i] = static_cast<float>(pqLight(i / 1023.0));
  return light;
}

constexpr double kHlgWhite = 3.17955;

Light hlgLights() {
  Light light;
  for (size_t i = 0; i < light.size(); ++i) {
    const double e = i / 1023.0;
    const double s = e > 0.5 ? std::exp((e - 0.55991073) / 0.17883277) + 0.28466892 : 4 * e * e;
    light[i] = static_cast<float>(s / kHlgWhite);
  }
  return light;
}

Rgb lightOf(uint32_t pixel, const Light& light, HdrSignal signal) {
  Rgb c{light[pixel >> 20 & 1023], light[pixel >> 10 & 1023], light[pixel & 1023]};
  if (signal == HdrSignal::Hlg) {
    static const auto gain = static_cast<float>(1000.0 / 203.0 / std::pow(12.0 / kHlgWhite, 1.2));
    const float y = std::max(0.2627002f * c[0] + 0.6779981f * c[1] + 0.0593017f * c[2], 1e-6f);
    const float ootf = gain * std::pow(y, 0.2f);
    for (float& v : c) v *= ootf;
  }
  return c;
}

HdrScene::Measured measure(const std::vector<uint32_t>& pixels, const Light& light,
                           HdrSignal signal) {
  float peak = 0;
  double logs = 0;
  for (const uint32_t pixel : pixels) {
    const float l = brightest(lightOf(pixel, light, signal));
    peak = std::max(peak, l);
    logs += std::log(std::max(l, 1e-3f));
  }
  return {std::exp(logs / static_cast<double>(pixels.size())), peak};
}

// hdrKnee(): the BT.2390 curve, tabled above its knee by the light's exponent
// and leading bits (128 steps for each doubling).
class Knee {
 public:
  // `peak`: the picture's brightest light, after the slope.
  Knee(const HdrTone& tone, float peak) : knee_(tone.knee), first_(step(tone.knee)) {
    if (!reaches(peak)) return;
    const double white = pqSignal(1), peakSignal = 3 * white - 2 * pqSignal(knee_);
    const double maxLum = white / peakSignal, ks = 1.5 * maxLum - 0.5;
    curve_.resize(step(peak) - first_ + 1);
    for (size_t i = 0; i < curve_.size(); ++i) {
      const double s = std::min(pqSignal(middle(first_ + static_cast<uint32_t>(i))) / peakSignal, 1.0);
      const double t = std::max(s - ks, 0.0) / (1 - ks), t2 = t * t, t3 = t2 * t;
      const double mapped = pqLight(((2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) +
                                     (-2 * t3 + 3 * t2) * maxLum) * peakSignal);
      curve_[i] = {static_cast<float>(mapped),
                   static_cast<float>(0.9 * std::pow(std::max(mapped - 0.18, 1e-6), 0.2))};
    }
  }
  void apply(Rgb& c) const {
    const float before = brightest(c);
    if (!reaches(before)) return;
    const Point top = at(before);
    for (float& v : c) {
      const float scaled = v * (top.light / before);
      v = scaled + top.blend * ((v < knee_ ? v : at(v).light) - scaled);
    }
  }

 private:
  struct Point {
    float light, blend;
  };
  static uint32_t step(float light) {
    uint32_t bits;
    std::memcpy(&bits, &light, sizeof(bits));
    return bits >> 16;
  }
  static float middle(uint32_t step) {
    const uint32_t bits = step << 16 | 0x8000;
    float light;
    std::memcpy(&light, &bits, sizeof(light));
    return light;
  }
  // At reference white (1) or negative, there is no knee.
  bool reaches(float light) const { return knee_ > 0 && knee_ < 1 && light >= knee_; }
  const Point& at(float light) const { return curve_[step(light) - first_]; }
  float knee_;
  uint32_t first_;
  std::vector<Point> curve_;
};

// hdrGamut(): to BT.709, out-of-gamut colours desaturated towards luma.
Rgb toBt709(const Rgb& l) {
  Rgb c{1.660491f * l[0] - 0.5876411f * l[1] - 0.0728499f * l[2],
        -0.1245505f * l[0] + 1.1328999f * l[1] - 0.0083494f * l[2],
        -0.0181508f * l[0] - 0.1005789f * l[1] + 1.1187297f * l[2]};
  const float low = std::min({c[0], c[1], c[2]});
  if (low < 0) {
    const float luma = 0.212639f * c[0] + 0.7151687f * c[1] + 0.0721923f * c[2];
    for (float& v : c) v += (luma - v) * (low / (low - luma));
  }
  const float scale = 1 / std::max(brightest(c), 1.0f);
  for (float& v : c) v = std::clamp(v * scale, 0.0f, 1.0f);
  return c;
}

// Linear light (0..1) as an sRGB byte.
constexpr int kSrgbSteps = 4095;
using Srgb = std::array<uint8_t, kSrgbSteps + 1>;

Srgb srgbBytes() {
  Srgb bytes;
  for (int i = 0; i <= kSrgbSteps; ++i) {
    const double l = i / double{kSrgbSteps};
    const double e = l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
    bytes[i] = static_cast<uint8_t>(std::lround(e * 255));
  }
  return bytes;
}

}  // namespace

void toneMap(std::vector<uint32_t>& pixels, HdrSignal signal) {
  static const Light pq = pqLights(), hlg = hlgLights();
  static const Srgb srgb = srgbBytes();
  const Light& light = signal == HdrSignal::Pq ? pq : hlg;
  const HdrScene::Measured measured = measure(pixels, light, signal);
  HdrScene scene;
  scene.start(measured);
  const HdrTone tone = scene.tone();
  const Knee knee(tone, static_cast<float>(measured.peak) * tone.slope);
  for (uint32_t& pixel : pixels) {
    Rgb c = lightOf(pixel, light, signal);
    for (float& v : c) v *= tone.slope;
    knee.apply(c);
    c = toBt709(c);
    pixel = 0xff000000u;
    for (int i = 0; i < 3; ++i)
      pixel |= uint32_t{srgb[static_cast<int>(c[i] * kSrgbSteps + 0.5f)]} << (16 - 8 * i);
  }
}
