// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// SteamVR's environment light: four colours spread around the horizon by
// direction, the room's light, which its sky, horizon and floor are lit by
// (shaders/aurora.frag). Include common.glsl first.
//
// The colours come as the square roots of linear light: what mixes them here
// is squared afterwards, as SteamVR's shaders do (src/aurora.cpp).

struct AuroraDraw {
  float sky[12];    // rgb of the colours toward -Z, +X, -X and +Z (after the turn), as the sky takes them
  float tiles[12];  // ... as the near floor's tiles take them
  vec4 turn;        // xy: cos and sin of the colours' turn about up; z: the shafts' phase;
                    // w: the room's brightness (1 ordinary, 0 theatre)
  vec4 lightMap;    // xy: diffuse map corner; w: horizon fade scale, negative without screen light
};

// How fast the colours fade above the horizon (SteamVR's Height h: 1 / (0.67 h),
// gone at 42° up at height 1), and below it, four times slower.
float auroraUpperScale(AuroraDraw a) { return abs(a.lightMap.w); }
float auroraLowerScale(AuroraDraw a) { return 0.25 * abs(a.lightMap.w); }

vec3 auroraEntry(float packed[12], int i) {
  return vec3(packed[3 * i], packed[3 * i + 1], packed[3 * i + 2]);
}

// How much of each colour lights direction d (unit, local space), before the
// fade above and below the horizon.
vec4 auroraWeights(vec3 d, vec4 turn) {
  float x = turn.x * d.x - turn.y * d.z;
  float z = turn.y * d.x + turn.x * d.z;
  return vec4(-z, x, -x, z);
}

// What is left of the colours toward direction d (unit), fading above and
// below the horizon.
float auroraFade(AuroraDraw a, vec3 d) {
  float v = clamp(1.0 - abs(d.y) * (d.y >= 0.0 ? auroraUpperScale(a) : auroraLowerScale(a)), 0.0, 1.0);
  return v * v;
}

// The light toward direction d (unit): what the sky is lit by there. fade:
// auroraFade(a, d). (Of the colours either side on each axis, only one lights d.)
vec3 auroraColour(AuroraDraw a, vec3 d, float fade) {
  vec4 w = auroraWeights(d, a.turn);
  vec3 across = w.y > 0.0 ? auroraEntry(a.sky, 1) : auroraEntry(a.sky, 2);
  vec3 along = w.w > 0.0 ? auroraEntry(a.sky, 3) : auroraEntry(a.sky, 0);
  return ((w.y * w.y) * across + (w.w * w.w) * along) * fade;
}

// The light a shiny tile reflects along r (unit): broader than the sky's,
// which is half of it, and fading upward as slowly as the sky does below.
vec3 auroraReflected(AuroraDraw a, vec3 r) {
  vec4 v = auroraWeights(r, a.turn);
  vec4 w = clamp(v, 0.0, 1.0);
  w = mix(w * w, 0.25 * v + 0.25, 0.5);
  float h = clamp(1.0 - abs(r.y) * auroraLowerScale(a), 0.0, 1.0);
  float vertical = mix(h * h, 0.22676, 0.5);
  vec3 c = vertical * (w.x * auroraEntry(a.tiles, 0) + w.y * auroraEntry(a.tiles, 1) +
                       w.z * auroraEntry(a.tiles, 2) + w.w * auroraEntry(a.tiles, 3));
  return c * c;
}

// The tiles' four colours' average: the light all around.
vec3 auroraAmbient(AuroraDraw a) {
  return 0.25 * (auroraEntry(a.tiles, 0) + auroraEntry(a.tiles, 1) + auroraEntry(a.tiles, 2) +
                 auroraEntry(a.tiles, 3));
}
