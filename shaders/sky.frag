#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The background behind the flat screen: a calm night sky with a faint
// aurora, rendered once at startup into a cubemap, a face per draw
// (SceneRenderer::createSky). The noise hashes whole lattice points, so a
// point has the same value from every cell around it, on every GPU: no seams.

layout(push_constant) uniform Push {
  int face;  // the cubemap's layer: +X, -X, +Y, -Y, +Z, -Z
} pc;
layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 fragColor;

const float PI = 3.14159265359;

// A point on a face (-1..1, y = -1 the top row) as the direction the cube
// samples it from (Vulkan's cube map face selection, inverted).
vec3 faceDirection(int face, vec2 p) {
  switch (face) {
    case 0: return vec3(1.0, -p.y, -p.x);
    case 1: return vec3(-1.0, -p.y, p.x);
    case 2: return vec3(p.x, 1.0, p.y);
    case 3: return vec3(p.x, -1.0, -p.y);
    case 4: return vec3(p.x, -p.y, 1.0);
    default: return vec3(-p.x, -p.y, -1.0);
  }
}

// ... and back: the face a direction falls on, and where.
vec2 facePoint(vec3 d, out int face) {
  vec3 a = abs(d);
  if (a.x >= a.y && a.x >= a.z) {
    face = d.x > 0.0 ? 0 : 1;
    return vec2(d.x > 0.0 ? -d.z : d.z, -d.y) / a.x;
  }
  if (a.y >= a.z) {
    face = d.y > 0.0 ? 2 : 3;
    return vec2(d.x, d.y > 0.0 ? d.z : -d.z) / a.y;
  }
  face = d.z > 0.0 ? 4 : 5;
  return vec2(d.z > 0.0 ? d.x : -d.x, -d.y) / a.z;
}

// lowbias32 (Chris Wellons' hash-prospector, public domain).
uint mixBits(uint x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
float hash(ivec2 p, uint seed) {
  return float(mixBits(uint(p.x) ^ mixBits(uint(p.y) ^ mixBits(seed))) >> 8) / 16777216.0;
}
// Value noise; its lattice repeats every `period` cells across (0: never).
// The seed picks the layout: the aurora across the front, ending behind you.
const uint kNoiseSeed = 305u;
float noise(vec2 p, int period) {
  ivec2 i = ivec2(floor(p));
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  ivec2 r = i + ivec2(1, 0);
  if (period > 0) {
    // Floored, as GLSL's % is undefined for negative operands.
    i.x -= period * int(floor(float(i.x) / float(period)));
    r.x -= period * int(floor(float(r.x) / float(period)));
  }
  return mix(mix(hash(i, kNoiseSeed), hash(r, kNoiseSeed), f.x),
             mix(hash(i + ivec2(0, 1), kNoiseSeed), hash(r + ivec2(0, 1), kNoiseSeed), f.x), f.y);
}
float noise(vec2 p) { return noise(p, 0); }
float fbm(vec2 p) {
  float v = 0.0, a = 0.5;
  for (int i = 0; i < 5; ++i) {
    v += a * noise(p);
    p *= 2.03;
    a *= 0.5;
  }
  return v;
}

// Stars on an equal-angle grid over each face (about 0.4° cells), a few
// cells in a hundred lit. A star stays inside its cell, so none is cut at a
// cell's or a face's edge.
float stars(vec3 dir) {
  const float kCells = 220.0;
  int face;
  vec2 q = atan(facePoint(dir, face)) * (4.0 / PI) * 0.5 + 0.5;
  vec2 grid = q * kCells;
  ivec2 cell = ivec2(floor(grid));
  uint seed = uint(face) + 1u;
  float h = hash(cell, seed);
  if (h <= 0.986) return 0.0;
  vec2 centre = 0.5 + 0.5 * (vec2(hash(cell, seed + 6u), hash(cell, seed + 12u)) - 0.5);
  float d = length(fract(grid) - centre);
  return d < 0.24 ? exp(-d * d / (0.13 * 0.13)) * (h - 0.986) / 0.014 * 0.3 : 0.0;
}

// The sky at a direction above the horizon: gradient, stars, aurora.
const vec3 kHorizon = vec3(0.010, 0.018, 0.034);  // the gradient's colour at the horizon
vec3 sky(float lon, float lat) {
  vec2 around = vec2(cos(lon), sin(lon));
  vec3 color = mix(kHorizon, vec3(0.002, 0.004, 0.010), smoothstep(0.0, 1.1, lat));
  vec3 dir = vec3(cos(lat) * sin(lon), sin(lat), -cos(lat) * cos(lon));
  // Stars dim towards the horizon, through more air.
  color += vec3(0.8, 0.85, 1.0) * stars(dir) * smoothstep(0.0, 0.15, lat);
  // Aurora: curtains along a wavy band, with fine vertical rays.
  float band = 0.40 + 0.08 * sin(lon * 2.0 + 0.7) + 0.08 * (fbm(around * 1.5 + 3.0) - 0.5);
  float above = lat - band;
  float curtain = exp(-max(-above, 0.0) * 16.0) * exp(-max(above, 0.0) * 3.0);
  float rays = 0.45 + 0.55 * pow(noise(around * 45.0), 2.0);
  float strength = smoothstep(0.38, 0.72, fbm(around * 1.2 + 11.0));
  float glow = curtain * rays * strength * (0.6 + 0.4 * fbm(around * 4.0 + 5.0));
  vec3 hue = mix(vec3(0.10, 0.85, 0.45), vec3(0.45, 0.20, 0.75), smoothstep(0.0, 0.35, above));
  color += hue * glow * 0.2 * smoothstep(0.0, 0.12, lat);
  return color;
}

// Ridged noise along the horizon: pointed crests (0..1).
float ridged(vec2 p, float sharp) {
  float v = 0.0, a = 0.5, total = 0.0;
  for (int i = 0; i < 6; ++i) {
    v += a * pow(1.0 - abs(2.0 * noise(p) - 1.0), sharp);
    total += a;
    p *= 2.03;
    a *= 0.5;
  }
  return v / total;
}

// The heights (radians) of the far and the near range's tops at a longitude.
const float kHighest = 0.006 + 0.10;  // above every top
vec2 ranges(float lon) {
  vec2 around = vec2(cos(lon), sin(lon));
  float far = 0.006 + 0.10 * pow(ridged(around * 2.4 + 31.0, 3.0), 1.3);
  float near = 0.003 + 0.05 * pow(ridged(around * 4.1 + 57.0, 2.2), 2.0);
  return vec2(far, near);
}

// How much of a texel w (radians) across, centred here, each range covers:
// a 2x2 box, the tops at two longitudes (they don't depend on the latitude).
vec2 cover(float lon, float lat, float w) {
  vec2 a = ranges(lon - 0.25 * w), b = ranges(lon + 0.25 * w);
  vec2 sum = vec2(0.0);
  for (int j = 0; j < 2; ++j) {
    float at = lat + (float(j) - 0.5) * 0.5 * w;
    sum += clamp((a - at) / (0.5 * w) + 0.5, 0.0, 1.0) + clamp((b - at) / (0.5 * w) + 0.5, 0.0, 1.0);
  }
  return sum * 0.25;
}

// Above the waterline: the sky behind two ranges of mountains, the far one
// hazy with the horizon's colour, the near one nearly black. w: a texel's size.
const vec3 kNear = vec3(0.0030, 0.0038, 0.0060);
vec3 landscape(float lon, float lat, float w) {
  vec3 color = sky(lon, lat);
  if (lat > kHighest + w) return color;
  vec2 c = cover(lon, lat, w);
  color = mix(color, mix(kNear, kHorizon, 0.55), c.x);
  return mix(color, kNear, c.y);
}

void main() {
  vec3 dir = normalize(faceDirection(pc.face, vNdc));
  float lon = atan(dir.x, -dir.z);  // 0 = straight ahead (-Z)
  float lat = asin(clamp(dir.y, -1.0, 1.0));
  // A texel's angle: its step across the face, less towards the edges.
  float w = abs(dFdx(vNdc.x)) / length(faceDirection(pc.face, vNdc));
  vec3 color;
  if (lat >= 0.0) {
    color = landscape(lon, lat, w);
  } else {
    // A still lake: the landscape mirrored, a little rippled further from
    // the waterline, reflecting as water does (Schlick's approximation):
    // much at a glancing angle, little looking down.
    float depth = -lat;
    const int kAround = 251;  // ripple cells around the lake (about 40 a radian)
    float ripple = (noise(vec2(lon / (2.0 * PI) * float(kAround), depth * 120.0), kAround) - 0.5) *
                   0.002 * clamp(depth * 30.0, 0.0, 1.0);
    float reflectance = 0.02 + 0.98 * pow(1.0 - sin(depth), 5.0);
    vec3 water = vec3(0.0020, 0.0028, 0.0045);
    color = mix(water, 0.5 * landscape(lon + ripple, depth, w), reflectance);
    color += kHorizon * 0.12 * exp(-depth / 0.006);  // mist on the waterline
  }
  fragColor = vec4(color, 1.0);
}
