// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_state.h"

#include <cstdint>
#include <vector>

// SteamVR's environment recreated (Environment::SteamVr, shaders/aurora.frag):
// SteamVR's sky lit by four colours around the horizon (the room's light),
// light shafts drifting over it, stars, a far floor and the near floor's
// tiles. Its colours and timing are SteamVR's own, read from its shaders and
// compositor; the noise behind the shafts is our own.
//
// While a flat picture shows, it turns into SteamVR's theatre look
// (TheatreLook): the room darkens, the shafts and the far floor fade out,
// the colours turn to the picture's (RoomColour) and toward the screen, and
// the screen lights the tiles (ScreenLight).

// The room's four colours: encoded RGB 0..1 in SteamVR's order, toward
// north, east, south and west before their turn about up.
struct AuroraPalette {
  float colours[4][3];
  float turn[2];  // cos, sin of their turn
};
// With no picture.
AuroraPalette auroraNominalPalette();

// What one frame shows of it (Surroundings fills it in).
struct AuroraScene {
  double seconds = 0;  // the shafts' clock
  float brightness = 1;  // the room's, B: 1 ordinary, 0 theatre (TheatreLook)
  float height = 1;  // how high the colours reach (SteamVR's Height, 0.5 to 8)
  AuroraPalette palette = auroraNominalPalette();
  bool screenLight = false;  // the screen lights the tiles (ScreenLight)
};

// shaders/aurora.glsl, AuroraDraw.
struct AuroraPush {
  float sky[4][3];     // the colours toward -Z, +X, -X, +Z (after the turn), as the sky squares them
  float tiles[4][3];   // ... as the tiles take them
  float turn[4];       // cos, sin of the colours' turn about up; the shafts' phase; the room's brightness
  float lightMap[4];  // xy: diffuse map corner; w: horizon fade scale, negative without screen light
};
static_assert(sizeof(AuroraPush) == 128, "AuroraPush must match shaders/aurora.glsl");

// The noise strip behind the shafts: kAuroraNoiseWidth texels and a mip
// chain down to one, each level's bytes starting kAuroraNoiseWidth bytes
// after the last's (R8_UNORM, repeated).
constexpr uint32_t kAuroraNoiseWidth = 64;
constexpr uint32_t kAuroraNoiseLevels = 7;
std::vector<uint8_t> auroraNoiseLevels();

// The draw's push constants for this frame. lightCorner: where the screen's
// light map starts (ScreenLight::diffuseCorner), if it lights the tiles.
AuroraPush auroraPush(const AuroraScene& scene, const float* lightCorner);
