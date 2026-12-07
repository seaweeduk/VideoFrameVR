#include "aurora.h"

#include <algorithm>
#include <cmath>

namespace {

// Our own noise strip, with the stock one's spread (62 to 194).
constexpr uint8_t kNoise[kAuroraNoiseWidth] = {
    72,  73,  84,  112, 143, 146, 118, 129, 166, 137, 100, 127, 134, 79,  62,  117,
    154, 117, 74,  99,  169, 192, 166, 158, 149, 123, 135, 172, 178, 128, 90,  114,
    122, 123, 148, 154, 155, 155, 115, 77,  88,  97,  76,  88,  152, 194, 184, 139,
    100, 112, 149, 150, 133, 156, 180, 193, 185, 126, 101, 142, 137, 123, 150, 117};

// SteamVR's first palette, toward north, east, south and west (sRGB), and
// how bright it is drawn.
constexpr uint32_t kPalette[4] = {0x0056D6, 0x0056D6, 0xBE20B8, 0xBE20B8};
constexpr float kPaletteBrightness = 0.85f;
// Its turn about up: 45°.
constexpr float kTurn = 0.70710678f;
// The shafts' drift per second.
constexpr double kPhasePerSecond = 0.001;

// The strip's last mip level: shaders/aurora.glsl's kNoiseGain is
// 255 / (3 * it), so that three samples average about 1.
constexpr int lastNoiseByte() {
  int level[kAuroraNoiseWidth] = {};
  for (uint32_t i = 0; i < kAuroraNoiseWidth; ++i) level[i] = kNoise[i];
  for (uint32_t n = kAuroraNoiseWidth; n > 1; n /= 2)
    for (uint32_t i = 0; i < n / 2; ++i) level[i] = (level[2 * i] + level[2 * i + 1] + 1) >> 1;
  return level[0];
}
static_assert(lastNoiseByte() == 132, "change kNoiseGain in shaders/aurora.glsl to 255 / (3 * it)");

float srgbToLinear(float c) {
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// The colours as a shader takes them, `tint` times as bright (encoded): the
// square roots of their light, in its order, toward -Z, +X, -X and +Z.
void shaderColours(const AuroraPalette& palette, float tint, float (*out)[3]) {
  const int order[4] = {0, 1, 3, 2};
  for (int i = 0; i < 4; ++i)
    for (int c = 0; c < 3; ++c)
      out[i][c] = std::sqrt(srgbToLinear(std::clamp(palette.colours[order[i]][c] * tint, 0.0f, 1.0f)));
}

}  // namespace

std::vector<uint8_t> auroraNoiseLevels() {
  std::vector<uint8_t> bytes(kAuroraNoiseWidth * kAuroraNoiseLevels);
  std::copy(std::begin(kNoise), std::end(kNoise), bytes.begin());
  for (uint32_t l = 1, n = kAuroraNoiseWidth / 2; l < kAuroraNoiseLevels; ++l, n /= 2) {
    const uint8_t* above = &bytes[(l - 1) * kAuroraNoiseWidth];
    uint8_t* level = &bytes[l * kAuroraNoiseWidth];
    for (uint32_t i = 0; i < n; ++i) level[i] = static_cast<uint8_t>((above[2 * i] + above[2 * i + 1] + 1) >> 1);
  }
  return bytes;
}

AuroraPalette auroraNominalPalette() {
  AuroraPalette p{};
  for (int i = 0; i < 4; ++i)
    for (int c = 0; c < 3; ++c)
      p.colours[i][c] = ((kPalette[i] >> (16 - 8 * c)) & 0xff) / 255.0f * kPaletteBrightness;
  p.turn[0] = kTurn;
  p.turn[1] = kTurn;
  return p;
}

AuroraPush auroraPush(const AuroraScene& scene, const float* lightCorner) {
  AuroraPush p{};
  // The sky's colours are tinted with the room's brightness, from 1 down to
  // half; the tiles' are not.
  const float b = scene.brightness;
  const float tint = b >= 1.0f ? 1.0f : b > 0.0f ? 0.5f * (b + 1.0f) : 0.5f;
  shaderColours(scene.palette, tint, p.sky);
  shaderColours(scene.palette, 1.0f, p.tiles);
  p.turn[0] = scene.palette.turn[0];
  p.turn[1] = scene.palette.turn[1];
  p.turn[2] = static_cast<float>(kPhasePerSecond * scene.seconds);
  p.turn[3] = b;
  if (lightCorner) {
    p.lightMap[0] = lightCorner[0];
    p.lightMap[1] = lightCorner[1];
    p.lightMap[3] = 1.0f;
  }
  return p;
}
