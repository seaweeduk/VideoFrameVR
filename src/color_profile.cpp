// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "color_profile.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace {

constexpr size_t kHeader = 128;  // of an ICC profile, before its tags
constexpr int kLinearMax = (1 << 14) - 1;

using Curve = std::array<double, 256>;  // each code's linear light, 0 to 1

struct Tag {
  const uint8_t* data = nullptr;
  size_t size = 0;
  double fixed(size_t at) const { return static_cast<int32_t>(AV_RB32(data + at)) / 65536.0; }
};

Tag findTag(const uint8_t* profile, size_t size, uint32_t name) {
  const size_t count = std::min<size_t>(AV_RB32(profile + kHeader), (size - kHeader - 4) / 12);
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* entry = profile + kHeader + 4 + i * 12;
    const size_t offset = AV_RB32(entry + 4), bytes = AV_RB32(entry + 8);
    if (AV_RB32(entry) == name && offset <= size && bytes <= size - offset)
      return {profile + offset, bytes};
  }
  return {};
}

double encodeSrgb(double v) {
  return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
}

// A "curv" (a gamma or a table) or "para" (a formula) tag.
bool readCurve(const Tag& tag, Curve& curve) {
  if (tag.size < 12) return false;
  const uint32_t type = AV_RB32(tag.data);
  if (type == AV_RB32("curv")) {
    const size_t count = AV_RB32(tag.data + 8);
    if (count > (tag.size - 12) / 2) return false;
    const auto entry = [&](size_t i) { return AV_RB16(tag.data + 12 + i * 2); };
    for (size_t code = 0; code < curve.size(); ++code) {
      const double x = code / 255.0;
      if (count < 2) {
        curve[code] = count ? std::pow(x, entry(0) / 256.0) : x;
        continue;
      }
      const double at = x * (count - 1);
      const size_t low = std::min(static_cast<size_t>(at), count - 2);
      curve[code] = (entry(low) + (at - low) * (entry(low + 1) - entry(low))) / 65535.0;
    }
    return true;
  }
  if (type != AV_RB32("para")) return false;
  // Each kind has these of g, a, b, c, d, e and f:
  //   y = (a x + b)^g + e  from d on, y = c x + f  below it
  constexpr size_t kParameters[] = {1, 3, 4, 5, 7};
  const unsigned kind = AV_RB16(tag.data + 8);
  if (kind >= std::size(kParameters) || tag.size < 12 + kParameters[kind] * 4) return false;
  double p[7] = {1, 1, 0, 0, 0, 0, 0};
  for (size_t i = 0; i < kParameters[kind]; ++i) p[i] = tag.fixed(12 + i * 4);
  auto [g, a, b, c, d, e, f] = p;
  if (kind == 1 || kind == 2) {
    e = f = kind == 2 ? c : 0;
    c = 0;
    d = a != 0 ? -b / a : 0;
  }
  for (size_t code = 0; code < curve.size(); ++code) {
    const double x = code / 255.0;
    curve[code] = x >= d ? std::pow(std::max(0.0, a * x + b), g) + e : c * x + f;
  }
  return true;
}

// What a photo's codes add to sRGB's linear channels, as steps of kLinearMax.
struct Conversion {
  std::array<std::array<int32_t, 3>, 256> adds[3];  // of red, green and blue
};

// False if the profile's colours are sRGB's or can't be converted.
bool readProfile(const uint8_t* profile, size_t size, Conversion& conversion) {
  if (size < kHeader + 4 || AV_RB32(profile + 16) != AV_RB32("RGB ") ||
      AV_RB32(profile + 20) != AV_RB32("XYZ "))
    return false;
  // From the profile's D50 XYZ to linear sRGB.
  constexpr double kToSrgb[3][3] = {{3.1338561, -1.6168667, -0.4906146},
                                    {-0.9787684, 1.9161415, 0.0334540},
                                    {0.0719453, -0.2289914, 1.4052427}};
  const char* const primaries[] = {"rXYZ", "gXYZ", "bXYZ"};
  const char* const curves[] = {"rTRC", "gTRC", "bTRC"};
  bool srgb = true;
  for (int from = 0; from < 3; ++from) {
    const Tag primary = findTag(profile, size, AV_RB32(primaries[from]));
    Curve curve;
    if (primary.size < 20 || !readCurve(findTag(profile, size, AV_RB32(curves[from])), curve))
      return false;
    double matrix[3];
    for (int to = 0; to < 3; ++to) {
      matrix[to] = 0;
      for (int i = 0; i < 3; ++i) matrix[to] += kToSrgb[to][i] * primary.fixed(8 + i * 4);
      srgb = srgb && std::abs(matrix[to] - (to == from)) < 0.005;
    }
    for (size_t code = 0; code < curve.size(); ++code) {
      const double linear = std::clamp(curve[code], 0.0, 1.0);
      srgb = srgb && std::abs(encodeSrgb(linear) * 255 - code) < 1;
      for (int to = 0; to < 3; ++to)
        conversion.adds[from][code][to] =
            static_cast<int32_t>(std::lround(matrix[to] * linear * kLinearMax));
    }
  }
  return !srgb;
}

}  // namespace

std::vector<uint8_t> srgbBytes(int steps) {
  std::vector<uint8_t> bytes(steps + 1);
  for (int i = 0; i <= steps; ++i)
    bytes[i] = static_cast<uint8_t>(std::lround(encodeSrgb(double(i) / steps) * 255));
  return bytes;
}

void convertToSrgb(const AVFrame* frame, int format, std::vector<uint32_t>& pixels) {
  const AVFrameSideData* side = av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE);
  Conversion conversion;
  if (!side || !readProfile(side->data, side->size, conversion)) return;
  const std::vector<uint8_t> encoded = srgbBytes(kLinearMax);
  const int red = format == AV_PIX_FMT_BGRA ? 2 : 0, blue = 2 - red;
  for (uint32_t& pixel : pixels) {
    auto* bytes = reinterpret_cast<uint8_t*>(&pixel);
    const auto& r = conversion.adds[0][bytes[red]];
    const auto& g = conversion.adds[1][bytes[1]];
    const auto& b = conversion.adds[2][bytes[blue]];
    const auto channel = [&](int i) {
      return encoded[std::clamp(r[i] + g[i] + b[i], 0, kLinearMax)];
    };
    bytes[red] = channel(0);
    bytes[1] = channel(1);
    bytes[blue] = channel(2);
  }
}
