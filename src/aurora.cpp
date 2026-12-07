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
// how bright it is drawn with no picture.
constexpr uint32_t kPalette[4] = {0x0056D6, 0x0056D6, 0xBE20B8, 0xBE20B8};
constexpr float kPaletteBrightness = 0.85f;
// Its turn about up: 45°.
constexpr float kTurn = 0.70710678f;
// How fast the colours fade above and below the horizon (gone at 42° up).
constexpr float kUpperScale = 1.49253726f, kLowerScale = 0.373134315f;
// The shafts' drift per second, and the far floor's brightness before
// squaring.
constexpr double kPhasePerSecond = 0.001;
constexpr float kFarFloor = 0.5f;
// The near tiles' own colour, linear, which their luma and the light all
// around scale: the Steam Frame driver's default floor colour (sRGB #bababa),
// used for all headsets; and how much of the colours they reflect.
constexpr float kTileColour = 0.49102085f;
constexpr float kTileReflection = 1.0f;

float srgbToLinear(float c) {
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// A palette colour as the shader takes it: the square root of its light.
void shaderColour(uint32_t rgb, float scale, float* out) {
  for (int c = 0; c < 3; ++c) {
    const float encoded = ((rgb >> (16 - 8 * c)) & 0xff) / 255.0f * scale;
    out[c] = std::sqrt(srgbToLinear(std::clamp(encoded, 0.0f, 1.0f)));
  }
  out[3] = 0;
}

// The strip and its mip levels, each texel the average of two above,
// rounded up.
std::vector<std::vector<uint8_t>> noiseChain() {
  std::vector<std::vector<uint8_t>> levels{{std::begin(kNoise), std::end(kNoise)}};
  while (levels.back().size() > 1) {
    const std::vector<uint8_t>& above = levels.back();
    std::vector<uint8_t> level(above.size() / 2);
    for (size_t i = 0; i < level.size(); ++i)
      level[i] = static_cast<uint8_t>((above[2 * i] + above[2 * i + 1] + 1) >> 1);
    levels.push_back(std::move(level));
  }
  return levels;
}

}  // namespace

std::vector<uint8_t> auroraNoiseLevels() {
  std::vector<uint8_t> bytes(kAuroraNoiseWidth * kAuroraNoiseLevels);
  const auto levels = noiseChain();
  for (uint32_t l = 0; l < kAuroraNoiseLevels && l < levels.size(); ++l)
    std::copy(levels[l].begin(), levels[l].end(), bytes.begin() + l * kAuroraNoiseWidth);
  return bytes;
}

AuroraPush auroraPush(const AuroraScene& scene) {
  // Three samples average about 1: the strip's mean is its last level.
  static const float noiseGain = 1.0f / (3.0f * noiseChain().back()[0] / 255.0f);
  AuroraPush p{};
  // Uploaded in the shader's order: north, east, west, south.
  const int order[4] = {0, 1, 3, 2};
  for (int i = 0; i < 4; ++i) shaderColour(kPalette[order[i]], kPaletteBrightness, p.colours[i]);
  p.turn[0] = kTurn;
  p.turn[1] = kTurn;
  p.turn[2] = kUpperScale;
  p.turn[3] = kLowerScale;
  p.shafts[0] = static_cast<float>(kPhasePerSecond * scene.seconds);
  p.shafts[1] = 0.0f;  // the sharpest level: the shafts at full strength
  p.shafts[2] = noiseGain;
  p.shafts[3] = kFarFloor;
  p.tiles[0] = kTileColour;
  p.tiles[1] = kTileReflection;
  return p;
}
