#pragma once

#include <cstdint>
#include <vector>

// SteamVR's environment recreated (Environment::SteamVr, shaders/aurora.frag):
// SteamVR's sky lit by four colours around the horizon (the room's light),
// light shafts drifting over it, stars, a far floor and the near floor's
// tiles. Its colours and timing are SteamVR's own, read from its shaders and
// compositor; the noise behind the shafts is our own.

// What one frame shows of it (Surroundings fills it in).
struct AuroraScene {
  double seconds = 0;  // the shafts' clock
};

// shaders/aurora.glsl, AuroraDraw.
struct AuroraPush {
  float colours[4][4];   // rgb: toward -Z, +X, -X, +Z (after the turn), as the shader squares them
  float turn[4];         // cos, sin of the colours' turn about up; height scales above and below
  float shafts[4];       // phase, noise level (< 0: none), noise gain, far floor brightness
  float tiles[4];        // the tiles' own colour (grey), how much of the colours they reflect
};
static_assert(sizeof(AuroraPush) == 112, "AuroraPush must match shaders/aurora.glsl");

// The noise strip behind the shafts: kAuroraNoiseWidth texels and a mip
// chain down to one, each level's bytes starting kAuroraNoiseWidth bytes
// after the last's (R8_UNORM, repeated).
constexpr uint32_t kAuroraNoiseWidth = 64;
constexpr uint32_t kAuroraNoiseLevels = 7;
std::vector<uint8_t> auroraNoiseLevels();

// The draw's push constants for this frame.
AuroraPush auroraPush(const AuroraScene& scene);
