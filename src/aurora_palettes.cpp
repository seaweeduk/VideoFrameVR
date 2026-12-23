// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only AND MIT

// SteamVR's built-in Aurora palettes and its Rainbow Speed.
//
// The OkHSL conversions below (toOklab to fromOkhsl) are adapted from
// Björn Ottosson's ok_color.h (https://bottosson.github.io/misc/ok_color.h),
// under the MIT license; see packaging/okhsl/. Its notice:
//
// Copyright(c) 2021 Björn Ottosson
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this softwareand associated documentation files(the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and /or sell copies
// of the Software, and to permit persons to whom the Software is furnished to do
// so, subject to the following conditions :
// The above copyright noticeand this permission notice shall be included in all
// copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "aurora_palettes.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>

namespace {

// Toward north, east, south and west (sRGB), and whether it is not turned
// (the four-colour ones), as SteamVR's compositor holds them.
struct Row {
  uint32_t colours[4];
  bool square;
};
constexpr Row kRows[kAuroraPaletteCount] = {
    {{0x0056D6, 0x0056D6, 0xBE20B8, 0xBE20B8}, false},
    {{0xD13434, 0xD13434, 0x4C67EB, 0x4C67EB}, false},
    {{0x13BA60, 0x13BA60, 0x0056D6, 0x0056D6}, false},
    {{0xAC6210, 0xAC6210, 0xBE20B8, 0xBE20B8}, false},
    {{0x1B8979, 0x1B8979, 0xAC6210, 0xAC6210}, false},
    {{0x7F7F7F, 0x7F7F7F, 0x333333, 0x333333}, false},
    {{0x00A2FF, 0xAC6210, 0x662500, 0xAC6210}, true},
    {{0xD97200, 0x157FB8, 0x044366, 0x157FB8}, true},
    {{0xD97200, 0x730539, 0x172172, 0x730539}, true},
    {{0x13BA60, 0x660463, 0x172172, 0x660463}, true},
    {{0xBE20B8, 0x154D13, 0x172172, 0x154D13}, true},
    {{0xD13434, 0x907313, 0x1B8979, 0x913FED}, true},
    {{0xD13434, 0xD13434, 0x580E0E, 0x580E0E}, false},
    {{0xBD5215, 0xBD5215, 0x4E1D03, 0x4E1D03}, false},
    {{0xAC6210, 0xAC6210, 0x462402, 0x462402}, false},
    {{0x907313, 0x907313, 0x3A2C03, 0x3A2C03}, false},
    {{0x6E8117, 0x6E8117, 0x2A3305, 0x2A3305}, false},
    {{0x3D8B39, 0x3D8B39, 0x143713, 0x143713}, false},
    {{0x1B8979, 0x1B8979, 0x06362F, 0x06362F}, false},
    {{0x157FB8, 0x157FB8, 0x03324C, 0x03324C}, false},
    {{0x4C67EB, 0x4C67EB, 0x172172, 0x172172}, false},
    {{0x913FED, 0x913FED, 0x3C0B6A, 0x3C0B6A}, false},
    {{0xBE20B8, 0xBE20B8, 0x4F034D, 0x4F034D}, false},
    {{0xD11F72, 0xD11F72, 0x58042C, 0x58042C}, false},
};
// The others' turn about up: 45°.
constexpr float kTurn = 0.70710678f;

// SteamVR's rainbow turns hue in OkHSL, Björn Ottosson's perceptual HSL
// (bottosson.github.io/posts/colorpicker), adapted from ok_color.h as below.
struct Lab {
  float L, a, b;
};
struct Rgb {
  float r, g, b;
};
struct Cusp {
  float L, C;
};
// The chroma at saturation 0.8's knee's start (c0), at it (mid) and at the
// gamut's edge (max), for a lightness and hue.
struct Chromas {
  float c0, mid, max;
};
struct Hsl {
  float angle;  // atan2(-b, -a): the hue in turns is 0.5 + angle / 2π
  float s, l;
};

constexpr float kToe1 = 0.206f, kToe2 = 0.03f, kToe3 = (1.0f + kToe1) / (1.0f + kToe2);

float decode(float c) {
  return c <= 0.04045f ? c * 0.07739938f : std::pow((c + 0.055f) * 0.94786733f, 2.4f);
}
float encode(float c) {
  return c > 0.0031308f ? 1.055f * std::pow(c, 0.41666666f) - 0.055f : 12.92f * c;
}

Lab toOklab(Rgb c) {
  const float l = std::cbrt(0.4122214708f * c.r + 0.5363325363f * c.g + 0.0514459929f * c.b);
  const float m = std::cbrt(0.2119034982f * c.r + 0.6806995451f * c.g + 0.1073969566f * c.b);
  const float s = std::cbrt(0.0883024619f * c.r + 0.2817188376f * c.g + 0.6299787005f * c.b);
  return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
          1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
          0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

// The LMS weights of a direction (a, b) in OKLab, and linear sRGB from LMS.
struct Lms {
  float l, m, s;
};
Lms lmsOf(float a, float b) {
  return {0.3963377774f * a + 0.2158037573f * b, -0.1055613458f * a - 0.0638541728f * b,
          -0.0894841775f * a - 1.2914855480f * b};
}
constexpr float kToRgb[3][3] = {{4.0767416621f, -3.3077115913f, 0.2309699292f},
                                {-1.2684380046f, 2.6097574011f, -0.3413193965f},
                                {-0.0041960863f, -0.7034186147f, 1.7076147010f}};
float row(int i, Lms v) { return kToRgb[i][0] * v.l + kToRgb[i][1] * v.m + kToRgb[i][2] * v.s; }

Rgb toLinear(Lab c) {
  const Lms k = lmsOf(c.a, c.b);
  const float l = c.L + k.l, m = c.L + k.m, s = c.L + k.s;
  const Lms cube{l * l * l, m * m * m, s * s * s};
  return {row(0, cube), row(1, cube), row(2, cube)};
}

// The most saturation (C / L) sRGB holds at a hue (a, b normalised): a
// polynomial guess and one Halley step.
float maxSaturation(float a, float b) {
  float k0, k1, k2, k3, k4;
  int channel;
  if (-1.88170328f * a - 0.80936493f * b > 1) {
    k0 = 1.19086277f, k1 = 1.76576728f, k2 = 0.59662641f, k3 = 0.75515197f, k4 = 0.56771245f;
    channel = 0;
  } else if (1.81444104f * a - 1.19445276f * b > 1) {
    k0 = 0.73956515f, k1 = -0.45954404f, k2 = 0.08285427f, k3 = 0.12541070f, k4 = 0.14503204f;
    channel = 1;
  } else {
    k0 = 1.35733652f, k1 = -0.00915799f, k2 = -1.15130210f, k3 = -0.50559606f, k4 = 0.00692167f;
    channel = 2;
  }
  float S = k0 + k1 * a + k2 * b + k3 * a * a + k4 * a * b;
  const Lms k = lmsOf(a, b);
  const float l_ = 1 + S * k.l, m_ = 1 + S * k.m, s_ = 1 + S * k.s;
  const Lms v{l_ * l_ * l_, m_ * m_ * m_, s_ * s_ * s_};
  const Lms d1{3 * k.l * l_ * l_, 3 * k.m * m_ * m_, 3 * k.s * s_ * s_};
  const Lms d2{6 * k.l * k.l * l_, 6 * k.m * k.m * m_, 6 * k.s * k.s * s_};
  const float f = row(channel, v), f1 = row(channel, d1), f2 = row(channel, d2);
  return S - f * f1 / (f1 * f1 - 0.5f * f * f2);
}

Cusp findCusp(float a, float b) {
  const float S = maxSaturation(a, b);
  const Rgb at = toLinear({1, S * a, S * b});
  const float L = std::cbrt(1 / std::max(std::max(at.r, at.g), at.b));
  return {L, L * S};
}

// Where the line from (L0, 0) to (L1, C1) leaves sRGB, as a fraction of it.
float gamutIntersection(float a, float b, float L1, float C1, float L0, Cusp cusp) {
  if ((L1 - L0) * cusp.C - (cusp.L - L0) * C1 <= 0)
    return cusp.C * L0 / (C1 * cusp.L + cusp.C * (L0 - L1));
  float t = cusp.C * (L0 - 1) / (C1 * (cusp.L - 1) + cusp.C * (L0 - L1));
  // One Halley step toward the upper edge.
  const float dL = L1 - L0, dC = C1;
  const Lms k = lmsOf(a, b);
  const Lms dt{dL + dC * k.l, dL + dC * k.m, dL + dC * k.s};
  const float L = L0 * (1 - t) + t * L1, C = t * C1;
  const float l_ = L + C * k.l, m_ = L + C * k.m, s_ = L + C * k.s;
  const Lms v{l_ * l_ * l_, m_ * m_ * m_, s_ * s_ * s_};
  const Lms d1{3 * dt.l * l_ * l_, 3 * dt.m * m_ * m_, 3 * dt.s * s_ * s_};
  const Lms d2{6 * dt.l * dt.l * l_, 6 * dt.m * dt.m * m_, 6 * dt.s * dt.s * s_};
  float step = FLT_MAX;
  for (int i = 0; i < 3; ++i) {
    const float f = row(i, v) - 1, f1 = row(i, d1), f2 = row(i, d2);
    const float u = f1 / (f1 * f1 - 0.5f * f * f2);
    if (u >= 0) step = std::min(step, -f * u);
  }
  return t + step;
}

float toe(float x) {
  const float y = kToe3 * x - kToe1;
  return 0.5f * (y + std::sqrt(y * y + 4 * kToe2 * kToe3 * x));
}
float toeInverse(float x) { return (x * x + kToe1 * x) / (kToe3 * (x + kToe2)); }

Chromas chromas(float L, float a, float b) {
  const Cusp cusp = findCusp(a, b);
  const float cMax = gamutIntersection(a, b, L, 1, L, cusp);
  const float sMax = cusp.C / cusp.L, tMax = cusp.C / (1 - cusp.L);
  const float k = cMax / std::min(L * sMax, (1 - L) * tMax);
  const float sMid = 0.11516993f + 1 / (7.44778970f + 4.15901240f * b +
                                        a * (-2.19557347f + 1.75198401f * b +
                                             a * (-2.13704948f - 10.02301043f * b +
                                                  a * (-4.24894561f + 5.38770819f * b + 4.69891013f * a))));
  const float tMid = 0.11239642f + 1 / (1.61320320f - 0.68124379f * b +
                                        a * (0.40370612f + 0.90148123f * b +
                                             a * (-0.27087943f + 0.61223990f * b +
                                                  a * (0.00299215f - 0.45399568f * b - 0.14661872f * a))));
  const float ca = L * sMid, cb = (1 - L) * tMid;
  const float mid = 0.9f * k * std::sqrt(std::sqrt(1 / (1 / (ca * ca * ca * ca) + 1 / (cb * cb * cb * cb))));
  const float c0a = L * 0.4f, c0b = (1 - L) * 0.8f;
  const float c0 = std::sqrt(1 / (1 / (c0a * c0a) + 1 / (c0b * c0b)));
  return {c0, mid, cMax};
}

// False for a grey (no hue to turn).
bool toOkhsl(const float rgb[3], Hsl& out) {
  const Lab lab = toOklab({decode(rgb[0]), decode(rgb[1]), decode(rgb[2])});
  const float C = std::sqrt(lab.a * lab.a + lab.b * lab.b);
  if (!(C > 0) || !(lab.L > 0)) return false;
  const float a = lab.a / C, b = lab.b / C;
  const Chromas cs = chromas(lab.L, a, b);
  float s;
  if (C < cs.mid) {
    const float k1 = 0.8f * cs.c0, k2 = 1 - k1 / cs.mid;
    s = 0.8f * (C / (k1 + k2 * C));
  } else {
    const float k1 = 0.2f * cs.mid * cs.mid * 1.25f * 1.25f / cs.c0, k2 = 1 - k1 / (cs.max - cs.mid);
    s = 0.8f + 0.2f * ((C - cs.mid) / (k1 + k2 * (C - cs.mid)));
  }
  out = {std::atan2(-lab.b, -lab.a), s, toe(lab.L)};
  return std::isfinite(s) && std::isfinite(out.l);
}

// Encoded sRGB, held to 0..1; hue in turns.
void fromOkhsl(float hue, float s, float l, float out[3]) {
  if (l >= 1.0f || l <= 0.0f) {
    std::fill(out, out + 3, l >= 1.0f ? 1.0f : 0.0f);
    return;
  }
  const float a = std::cos(6.2831855f * hue), b = std::sin(6.2831855f * hue);
  const float L = toeInverse(l);
  const Chromas cs = chromas(L, a, b);
  float C;
  if (s < 0.8f) {
    const float t = 1.25f * s, k1 = 0.8f * cs.c0, k2 = 1 - k1 / cs.mid;
    C = t * k1 / (1 - k2 * t);
  } else {
    const float t = (s - 0.8f) * 5.0f;
    const float k1 = 0.2f * cs.mid * cs.mid * 1.25f * 1.25f / cs.c0, k2 = 1 - k1 / (cs.max - cs.mid);
    C = cs.mid + t * k1 / (1 - k2 * t);
  }
  const Rgb rgb = toLinear({L, C * a, C * b});
  const float linear[3] = {rgb.r, rgb.g, rgb.b};
  for (int c = 0; c < 3; ++c) {
    const float e = encode(linear[c]);
    out[c] = e >= 0.0f ? std::min(e, 1.0f) : 0.0f;  // NaN to 0, as SteamVR's
  }
}

// One colour as SteamVR's rainbow shows it: its saturation held to `most`,
// then its hue turned by `turn`.
void rainbowColour(const float in[3], float most, float turn, float out[3]) {
  Hsl hsl;
  if (!toOkhsl(in, hsl)) {
    std::copy(in, in + 3, out);
    return;
  }
  constexpr float kTurnsPerRadian = 0.15915494f;
  float held[3];
  fromOkhsl(hsl.angle * kTurnsPerRadian + 0.5f, std::min(most, hsl.s), hsl.l, held);
  if (!toOkhsl(held, hsl)) {
    std::copy(held, held + 3, out);
    return;
  }
  fromOkhsl(std::fmod(turn + 1.5f + hsl.angle * kTurnsPerRadian, 1.0f), hsl.s, hsl.l, out);
}

}  // namespace

AuroraPalette builtInAuroraPalette(int index, float brightness) {
  const Row& r = kRows[index >= 0 && index < kAuroraPaletteCount ? index : 0];
  AuroraPalette p{};
  for (int i = 0; i < 4; ++i)
    for (int c = 0; c < 3; ++c)
      p.colours[i][c] = ((r.colours[i] >> (16 - 8 * c)) & 0xff) / 255.0f * brightness;
  p.turn[0] = r.square ? 1.0f : kTurn;
  p.turn[1] = r.square ? 0.0f : kTurn;
  return p;
}

AuroraPalette auroraRainbow(const AuroraPalette& palette, float hueSpeed, double seconds) {
  if (!(std::abs(hueSpeed) > 1e-5f)) return palette;
  // The saturation eases from all of it to 85% over 0.02 turns of hue.
  const double eased = seconds / static_cast<double>(0.02f / hueSpeed);
  float most = 1.0f;
  if (eased > 1.0) most = 0.85f;
  else if (eased >= 0.0) most = 1.0f - 0.14999998f * static_cast<float>((3.0 - 2.0 * eased) * eased * eased);
  const float turn = std::fmod(static_cast<float>(seconds) * hueSpeed, 1.0f);
  AuroraPalette out = palette;
  for (int i = 0; i < 4; ++i) rainbowColour(palette.colours[i], most, turn, out.colours[i]);
  return out;
}
