// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The tiled floor around the floor's origin, as SteamVR lays it: 5 cm tiles
// out to 3.5 m, shrinking over the last 0.5 m, each a little brighter or
// darker and tilted than its neighbours. Positions are in the floor's own
// axes (metres, x right, z toward the back). Include common.glsl first.

const float kTilePitch = 0.0508;
const float kTileRadius = 3.5;
const float kTileFade = 0.5;
// How far a tile's normal may lean: asin(1.5°).
const float kTileTilt = 0.0261769;

struct FloorTile {
  vec2 centre;     // where it is
  float halfSize;  // half its side; 0: none here
  float angle;     // its turn about up (radians)
  vec3 normal;     // in the floor's axes
  float luma;      // its brightness
};

// A number in [0, 1) from n, the same on every GPU.
float tileHash(uint n) {
  n ^= n >> 10u;
  n *= 9u;
  n ^= n >> 6u;
  n = n - 1u - (n << 11u);
  n ^= n >> 16u;
  return float(n & 0x7fffffu) / 8388608.0;
}

// Tile i's seed, and its jitter from it: -1..1 on each axis.
uint tileSeed(ivec2 i) { return (uint(i.y) << 20u) - 32767u * uint(i.x) - 1u; }
vec2 tileJitter(uint s) {
  return vec2(2.0 * tileHash(4u * s + 3u) - 1.0, 2.0 * tileHash(8u * s + 7u) - 1.0);
}

// How whole tile i is: 1 out to 3 m, then less, to 0 at 3.5 m.
float tileSize(ivec2 i) { return min(1.0, (kTileRadius - length(vec2(i) * kTilePitch)) / kTileFade); }

// Tile i where it is whole, f = tileSize(i) = 1: on its grid point, unturned
// and touching its neighbours. (f is given, not assumed, so that what is
// worked out from its size comes out as floorTile()'s to the bit.)
FloorTile wholeTile(ivec2 i, float f) {
  FloorTile t;
  uint s = tileSeed(i);
  vec2 u = tileJitter(s);
  t.centre = vec2(i) * kTilePitch;
  t.halfSize = 0.5 * kTilePitch * f;
  t.angle = 0.0;
  t.normal = normalize(vec3(kTileTilt * u.x, 1.0, kTileTilt * u.y));
  t.luma = 0.15 + 0.025 * tileHash(s);
  return t;
}

// The tile at index i (its centre i * kTilePitch before its jitter).
FloorTile floorTile(ivec2 i) {
  float f = tileSize(i);
  FloorTile t = wholeTile(i, f);
  vec2 grid = t.centre;
  vec2 u = tileJitter(tileSeed(i));
  t.halfSize = f < 0.1 ? 0.0 : 0.5 * kTilePitch * f;
  t.centre = grid + u * (0.5 * kTilePitch - t.halfSize) * 0.25 * f * f;
  t.angle = f < 1.0 ? (1.0 - f * f) * (atan(abs(t.centre.y), abs(t.centre.x)) - 0.25 * PI) : 0.0;
  return t;
}

// How much of a tile's light its black outline leaves: a pixel wide, as the
// Frame draws it (lines over the tiles), and where tiles get smaller than a
// few pixels, the share of each it darkens. inside: metres to the nearest
// edge along each of the tile's axes; pixels: a pixel's footprint along them.
float tileOutline(vec2 inside, vec2 pixels, float halfSize) {
  vec2 exact = clamp(1.0 - inside / pixels, 0.0, 1.0);
  vec2 share = clamp(pixels / (2.0 * halfSize), 0.0, 1.0);
  vec2 line = mix(exact, share, clamp(pixels / halfSize - 0.5, 0.0, 1.0));
  return (1.0 - line.x) * (1.0 - line.y);
}

#ifdef FRAGMENT_SIZE
// A fragment wider than a display pixel in a coarse region
// along two axes, dx and dy its derivatives along them: on each, a display
// pixel's footprint, the first of n display pixels across the fragment
// (around its middle, at 0) and the step to the next. What a fine line
// darkens of such a fragment is the average of what it gives those display
// pixels, so that it stays a display pixel wide, as bright on average as
// at full rate (each axis on its own: lines along the axes).
struct DisplayPixels {
  vec2 footprint;
  vec2 first;
  vec2 step;
  int n;
};

DisplayPixels displayPixels(vec2 dx, vec2 dy) {
  DisplayPixels d;
  ivec2 size = fragmentSize();
  d.footprint = max(abs(dx) / size.x + abs(dy) / size.y, vec2(1e-6));
  vec2 span = abs(dx) + abs(dy) - d.footprint;  // from the first one's middle to the last's
  d.n = max(size.x, size.y);
  d.first = -0.5 * span;
  d.step = span / float(d.n - 1);
  return d;
}

// tileOutline() for such a fragment. q: its middle from the tile's centre,
// in the tile's axes; dx, dy: its derivatives along them. Each display
// pixel's distance is to the nearest edge a pitch apart (a neighbour's own
// outline beyond it).
float coarseOutline(vec2 q, vec2 dx, vec2 dy, float halfSize) {
  DisplayPixels d = displayPixels(dx, dy);
  vec2 at = q + d.first;
  vec2 line = vec2(0.0);
  for (int k = 0; k < d.n; ++k, at += d.step) {
    vec2 x = at - kTilePitch * round(at / kTilePitch);
    line += clamp(1.0 - abs(halfSize - abs(x)) / d.footprint, 0.0, 1.0);
  }
  vec2 pixels = d.footprint;
  vec2 share = clamp(pixels / (2.0 * halfSize), 0.0, 1.0);
  line = mix(line / float(d.n), share, clamp(pixels / halfSize - 0.5, 0.0, 1.0));
  return (1.0 - line.x) * (1.0 - line.y);
}
#endif

// The tile under floor point p: how much of the pixel it covers (its outline
// smoothed over the pixel's footprint; dx, dy: dFdx(p), dFdy(p)) and how
// much of its light its outline leaves.
FloorTile tileAt(vec2 p, vec2 dx, vec2 dy, out float coverage, out float edgeShade) {
  coverage = 0.0;
  edgeShade = 1.0;
  FloorTile t = floorTile(ivec2(round(p / kTilePitch)));
  if (t.halfSize <= 0.0) return t;
  float c = cos(t.angle), s = sin(t.angle);
  mat2 toTile = mat2(c, -s, s, c);
  vec2 q = toTile * (p - t.centre);
  vec2 inside = t.halfSize - abs(q);  // metres to the nearest edge on each axis
  vec2 reach = max(abs(dx) + abs(dy), vec2(1e-6));
  // Its own outline, except where its neighbour meets it (no gap); and where
  // tiles get smaller than a pixel, the share of the floor they cover.
  float gap = kTilePitch - 2.0 * t.halfSize;
  vec2 covered = mix(vec2(1.0), clamp(inside / reach + 0.5, 0.0, 1.0), clamp(gap / reach, 0.0, 1.0));
  float area = (2.0 * t.halfSize / kTilePitch) * (2.0 * t.halfSize / kTilePitch);
  coverage = mix(covered.x * covered.y, area, clamp(max(reach.x, reach.y) / kTilePitch - 0.5, 0.0, 1.0));
#ifdef FRAGMENT_SIZE
  if (fragmentSize() != ivec2(1)) {
    edgeShade = coarseOutline(q, toTile * dx, toTile * dy, t.halfSize);
    return t;
  }
#endif
  vec2 pixels = max(abs(toTile * dx) + abs(toTile * dy), vec2(1e-6));
  edgeShade = tileOutline(inside, pixels, t.halfSize);
  return t;
}
