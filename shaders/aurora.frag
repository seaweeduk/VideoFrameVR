#version 450
#extension GL_GOOGLE_include_directive : require
#ifdef FRAGMENT_DENSITY
#extension GL_EXT_fragment_invocation_density : require
#endif

// SteamVR's environment, recreated (SceneRenderer::drawAurora): light shafts
// over a flat horizon, a band of light along it, a far floor with a
// one-metre grid, stars, and the near floor's tiles, all lit by the four
// colours of aurora.glsl. Behind everything else, with background.vert's
// view ray. SteamVR draws these in that order, the stars added and the
// tiles over all. Built again with FRAGMENT_DENSITY for a device with
// density maps (Pipelines), where a coarse fragment keeps the tiles'
// outline and the far floor's lines as fine as at full rate.

#include "common.glsl"
#include "aurora.glsl"
#include "floor_tiles.glsl"

DECLARE_PUSH(AuroraDraw)
layout(set = 0, binding = 0) uniform sampler2D noiseStrip;  // 64 x 1, repeating, mipmapped
layout(location = 0) in vec3 vRay;
layout(location = 0) out vec4 fragColor;

// The shafts' brightness toward d at noise level `level`: three samples of
// the strip drifting apart around the horizon. 1 without shafts.
float shafts(vec3 d, float level) {
  if (level < 0.0) return 1.0;
  float u = atan(-d.x, d.z) * (0.5 / PI);  // turns: 0 toward +Z, a quarter toward -X
  vec3 q = vec3(5.0, 3.0, 2.0) * (4.0 * u + vec3(0.345821, 0.762110, 0.164000) +
                                  pc.draw.shafts.x * vec3(-1.4142136, 1.7320508, -2.2360680));
  float n = textureLod(noiseStrip, vec2(q.x, 0.5), level).r +
            textureLod(noiseStrip, vec2(q.y, 0.5), level).r +
            textureLod(noiseStrip, vec2(q.z, 0.5), level).r;
  return pc.draw.shafts.z * n;
}

// A number in [0, 1) from n, well mixed even for neighbouring n (PCG).
float starHash(uint n) {
  uint state = n * 747796405u + 2891336453u;
  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return float(((word >> 22u) ^ word) & 0xffffffu) / 16777216.0;
}

// How bright a star is, spread as SteamVR's are: about one in 43 from 0.3
// to full white, of the rest half dimmer than 0.032, a quarter brighter
// than 0.057.
float starLight(uint seed) {
  float h = starHash(seed + 3u);
  if (h > 0.977) return mix(0.3, 1.0, (h - 0.977) / 0.023);
  float z = (starHash(seed + 4u) + starHash(seed + 5u) + starHash(seed + 6u) - 1.5) * 2.0;
  return 0.032 * exp(0.68 * z);
}

// A star field of about 9000 over the sphere, one at most in each of
// 40 x 40 cells on each face of a cube around the eye, each a soft spot
// 0.144° across. pixel: the angle a pixel spans (radians); a star smaller
// than about a pixel spreads over one, keeping its light.
float stars(vec3 d, float pixel) {
  vec3 a = abs(d);
  vec2 f;
  uint face;
  if (a.x >= a.y && a.x >= a.z) {
    f = d.yz / a.x;
    face = d.x > 0.0 ? 0u : 1u;
  } else if (a.y >= a.z) {
    f = d.xz / a.y;
    face = d.y > 0.0 ? 2u : 3u;
  } else {
    f = d.xy / a.z;
    face = d.z > 0.0 ? 4u : 5u;
  }
  const float kCells = 40.0;
  vec2 cell = floor((f * 0.5 + 0.5) * kCells);
  uint seed = (uint(cell.x) + uint(cell.y) * 64u + face * 4096u) * 4u;
  if (starHash(seed) > 0.95) return 0.0;
  vec2 at = (cell + 0.05 + 0.9 * vec2(starHash(seed + 1u), starHash(seed + 2u))) / kCells * 2.0 - 1.0;
  vec3 s = face < 2u ? vec3(face == 0u ? 1.0 : -1.0, at.x, at.y)
         : face < 4u ? vec3(at.x, face == 2u ? 1.0 : -1.0, at.y)
                     : vec3(at.x, at.y, face == 4u ? 1.0 : -1.0);
  const float kHalfSide = 0.00125664;  // 0.072°: SteamVR's star sprite, white in the middle,
                                       // black from 13/16 of the way out
  float spread = max(1.0, 0.7 * pixel / kHalfSide);
  float x = length(d - normalize(s)) / (kHalfSide * spread);
  if (x >= 0.55) return 0.0;
  return starLight(seed) * (1.0 - smoothstep(0.15, 0.55, x)) / (spread * spread);
}

// What the far floor's lines, one metre apart on the half metres and 1 cm
// wide, leave of its light along each axis: 0.3 on a line, less where they
// are finer than a pixel. SteamVR's own formula. footprint: fwidth(p).
vec2 gridCell(vec2 p, vec2 footprint) {
  vec2 edge = 0.5 - abs(mod(abs(p) + 0.5, 1.0) - 0.5);
  vec2 fp = max(footprint, vec2(1e-6));
  vec2 halfFootprint = 0.5 * fp;
  vec2 width = max(vec2(0.005), halfFootprint);
  vec2 ramp = clamp((edge - width + halfFootprint) / fp, 0.0, 1.0);
  return 1.0 - (1.0 - ramp) * (0.005 * min(vec2(200.0), 1.0 / fp));
}

// ... and of the pixel. dx, dy: dFdx(p), dFdy(p); a fragment wider than a
// display pixel averages its display pixels' (displayPixels()).
float gridShade(vec2 p, vec2 dx, vec2 dy) {
  vec2 cell;
#ifdef FRAGMENT_DENSITY
  if (gl_FragSizeEXT != ivec2(1)) {
    DisplayPixels d = displayPixels(dx, dy);
    vec2 at = p + d.first;
    cell = vec2(0.0);
    for (int k = 0; k < d.n; ++k, at += d.step) cell += gridCell(at, d.footprint);
    cell /= float(d.n);
  } else
#endif
    cell = gridCell(p, abs(dx) + abs(dy));
  return mix(0.30, 1.0, cell.x * cell.y);
}

// A tile's light along the view ray d (unit): dark, lit by the room's light
// all around and a little of the colours it reflects.
vec3 tileLight(AuroraDraw a, vec3 d, FloorTile t) {
  return a.tiles.x * t.luma * 0.22676 * auroraAmbient(a) +
         a.tiles.y * auroraReflected(a, reflect(d, t.normal));
}

void main() {
  AuroraDraw a = pc.draw;
  EyeData e = currentEye();
  vec3 d = normalize(vRay);
  float pixel = length(fwidth(d));

  // Which side of the floor the ray stays on, and where it meets the floor
  // otherwise, in the floor's axes. (Derivatives before any branch: they
  // need every pixel of the quad.)
  float height = e.position.y;
  float skySide = smoothstep(-0.005, 0.0, height >= 0.0 ? d.y : -d.y);
  vec2 p = e.position.xz + d.xz * (abs(height) / max(abs(d.y), 1e-4));
  vec2 dx = dFdx(p), dy = dFdy(p);
  vec2 footprint = abs(dx) + abs(dy);

  // Over a whole tile, on the floor's side alone, with the tiles opaque: the
  // tile is all there is, as tileAt() finds it there (unturned, on its grid
  // point, touching its neighbours, covering the pixel however wide).
  if (skySide == 0.0 && dot(p, p) < kTileRadius * kTileRadius) {
    ivec2 i = ivec2(round(p / kTilePitch));
    float f = tileSize(i);
    vec2 reach = max(footprint, vec2(1e-6));
    if (f >= 1.0) {
      FloorTile t = wholeTile(i, f);
      float edgeShade;
#ifdef FRAGMENT_DENSITY
      if (gl_FragSizeEXT != ivec2(1))
        edgeShade = coarseOutline(p - t.centre, dx, dy, t.halfSize);
      else
#endif
        edgeShade = tileOutline(t.halfSize - abs(p - t.centre), reach, t.halfSize);
      fragColor = vec4(tileLight(a, d, t) * edgeShade, 1.0);
      return;
    }
  }
  vec3 c = auroraColour(a, d);

  // The sky, its shafts softer toward the floor; the far floor, lit by the
  // colours alone.
  // (No shafts where neither the sky nor the band shows: the floor's middle,
  // or past where the colours fade out.)
  float b = clamp(1.0 - 3.5 * abs(d.y), 0.0, 1.0);
  bool lit = (skySide > 0.0 || b > 0.0) && any(greaterThan(c, vec3(0.0)));
  float level = a.shafts.y < 0.0 || !lit ? -1.0 : mix(a.shafts.y, 6.0, 0.15 * (1.0 - skySide));
  float n = shafts(d, level);
  vec3 rgb = c * n;
  rgb *= rgb;
  if (skySide < 1.0) {
    vec3 far = c * a.shafts.w;
    far *= far * (a.shafts.w > 0.0 ? gridShade(p, dx, dy) : 0.0);
    rgb = mix(far, rgb, skySide);
  }

  // The band of light along the horizon, above and below it.
  if (b > 0.0) {
    b *= b;
    b *= b;
    b *= b;
    vec3 band = mix(c, vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), 0.15) * mix(n, 1.0, 0.25);
    rgb += b * band * band;
  }

  // Stars, fading in over the first 5.7° above the horizon.
  float starsUp = clamp(10.0 * d.y, 0.0, 1.0);
  if (starsUp > 0.0) rgb += (starsUp * starsUp) * stars(d, pixel);

  // The near floor's tiles, over everything: dark, lit by the room's light
  // all around and a little of the colours they reflect.
  if (skySide < 1.0 && dot(p, p) < kTileRadius * kTileRadius) {
    float coverage, edgeShade;
    FloorTile t = tileAt(p, dx, dy, coverage, edgeShade);
    if (coverage > 0.0)
      rgb = mix(rgb, tileLight(a, d, t) * edgeShade, coverage * (1.0 - skySide));
  }
  fragColor = vec4(rgb, 1.0);
}
