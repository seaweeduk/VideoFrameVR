#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#ifdef FRAGMENT_SIZE
#include "fragment_size.glsl"
#endif

// SteamVR's environment, recreated (SceneRenderer::drawAurora): light shafts
// over a flat horizon, a band of light along it, a far floor with a
// one-metre grid, stars, and the near floor's tiles, all lit by the four
// colours of aurora.glsl, and with the screen's light on the tiles
// (ScreenLight). Behind everything else, with background.vert's view ray.
// SteamVR draws these in that order, the stars added and the tiles over all.
// The FRAGMENT_SIZE variants keep the tiles' outline and the far floor's
// lines as fine in a coarse fragment as at full rate.

#include "common.glsl"
#include "aurora.glsl"
#include "floor_tiles.glsl"
#include "screen_light.glsl"

DECLARE_PUSH(AuroraDraw)
layout(set = 0, binding = 0) uniform sampler2D noiseStrip;  // 64 x 1, repeating, mipmapped
layout(set = 0, binding = 1) uniform sampler2D lightMaps;   // screen_light.glsl's (bilinear, clamped)
layout(location = 0) in vec3 vRay;
layout(location = 0) out vec4 fragColor;

// Three samples of the strip average about 1: 255 / (3 * its last mip
// level's byte), checked in src/aurora.cpp.
const float kNoiseGain = 0.6439394;
// The tiles' own colour, linear, which their luma and the light all around
// scale: the Steam Frame driver's default floor colour (sRGB #bababa), used
// for all headsets.
const float kTileColour = 0.49102085;

// The shafts' brightness toward d at noise level `level`: three samples of
// the strip drifting apart around the horizon. 1 without shafts.
float shafts(vec3 d, float level) {
  if (level < 0.0) return 1.0;
  float u = atan(-d.x, d.z) * (0.5 / PI);  // turns: 0 toward +Z, a quarter toward -X
  vec3 q = vec3(5.0, 3.0, 2.0) * (4.0 * u + vec3(0.345821, 0.762110, 0.164000) +
                                  pc.draw.turn.z * vec3(-1.4142136, 1.7320508, -2.2360680));
  float n = textureLod(noiseStrip, vec2(q.x, 0.5), level).r +
            textureLod(noiseStrip, vec2(q.y, 0.5), level).r +
            textureLod(noiseStrip, vec2(q.z, 0.5), level).r;
  return kNoiseGain * n;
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
#ifdef FRAGMENT_SIZE
  if (fragmentSize() != ivec2(1)) {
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

// The screen's diffuse light on the floor at local point xz, within the
// tiles' reach: its map read bilinearly, as SteamVR reads it. (The map's
// part reaches past the tiles by more than a texel every way.)
vec3 diffuseLight(vec2 xz) {
  return textureLod(lightMaps, (xz - pc.draw.lightMap.xy) / (kDiffuseTexel * kAtlasSize), 0.0).rgb;
}

// This eye's specular light from the screen on the tile at floor point p
// (the floor's axes), within the tiles' reach: its texel.
vec3 specularLight(vec2 p, int eye) {
  return texelFetch(lightMaps, specularCorner(eye) + ivec2(floor(p / kTilePitch + kSpecularHalf)), 0).rgb;
}

// A tile's light along the view ray d (unit): dark, lit by the room's light
// all around, the screen's and a little of the colours it reflects; k: what
// the room's brightness leaves of it. p: where the ray meets the floor.
vec3 tileLight(AuroraDraw a, vec3 d, FloorTile t, vec2 p, int eye, float k) {
  vec3 light = 0.22676 * auroraAmbient(a);
  vec3 shine = vec3(0.0);
  if (a.lightMap.w > 0.0) {
    light += 10.0 * diffuseLight(p);
    shine = specularLight(p, eye);
  }
  return (kTileColour * k) * t.luma * light + (k * k) * auroraReflected(a, reflect(d, t.normal)) + shine;
}

void main() {
  AuroraDraw a = pc.draw;
  // What the room's brightness sets (SteamVR's compositor): how soft the
  // shafts are (none when darkest), the far floor's light (none when
  // darkest) and the tiles' (a quarter when darkest).
  float bright = a.turn.w;
  float soft = 1.0 - clamp(bright, 0.0, 1.0);
  float farGain = 0.5 * bright;
  float k = bright >= 1.0 ? 1.0 : bright > 0.0 ? 0.25 + 0.75 * pow(bright, 2.2) : 0.25;
  EyeData e = currentEye();
  vec3 d = normalize(vRay);
  // The ray's derivatives, before any branch: they need every pixel of the
  // quad.
  vec3 ddx = dFdx(d), ddy = dFdy(d);

  // Which side of the floor the ray stays on, and how much of the band of
  // light along the horizon it sees.
  float height = e.position.y;
  float skySide = smoothstep(-0.005, 0.0, height >= 0.0 ? d.y : -d.y);
  float b = clamp(1.0 - 3.5 * abs(d.y), 0.0, 1.0);

  // On the floor's side, where the ray meets the floor in the floor's axes,
  // and how far that moves to the next pixel: from the ray's own
  // derivatives, through t, how far it goes to the floor (g: t's change with
  // d.y over d.y's change).
  vec2 p = vec2(0.0), dx = vec2(0.0), dy = vec2(0.0);
  bool tiled = false;
  if (skySide < 1.0) {
    float t = abs(height) / max(abs(d.y), 1e-4);
    p = e.position.xz + d.xz * t;
    float g = abs(d.y) > 1e-4 ? t / d.y : 0.0;
    dx = t * ddx.xz - d.xz * (g * ddx.y);
    dy = t * ddy.xz - d.xz * (g * ddy.y);
    tiled = dot(p, p) < kTileRadius * kTileRadius;
    if (skySide == 0.0) {
      // Over a whole tile, on the floor's side alone: the tile is all there
      // is, as tileAt() finds it there (unturned, on its grid point,
      // touching its neighbours, covering the pixel however wide).
      if (tiled) {
        ivec2 i = ivec2(round(p / kTilePitch));
        float f = tileSize(i);
        if (f >= 1.0) {
          FloorTile t = wholeTile(i, f);
          float edgeShade;
#ifdef FRAGMENT_SIZE
          if (fragmentSize() != ivec2(1))
            edgeShade = coarseOutline(p - t.centre, dx, dy, t.halfSize);
          else
#endif
            edgeShade = tileOutline(t.halfSize - abs(p - t.centre), max(abs(dx) + abs(dy), vec2(1e-6)),
                                    t.halfSize);
          fragColor = vec4(tileLight(a, d, t, p, int(e.position.w), k) * edgeShade, 1.0);
          return;
        }
      } else if (b == 0.0 && farGain <= 0.0001 && d.y <= 0.0) {
        // Past the tiles and the band, with the far floor dark: nothing.
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
      }
    }
  }

  // The colours, where something shows them: the sky, the band or a lit far
  // floor.
  float fade = auroraFade(a, d);
  bool coloured = fade > 0.0 && (skySide > 0.0 || b > 0.0 || farGain > 0.0001);
  vec3 c = coloured ? auroraColour(a, d, fade) : vec3(0.0);

  // The sky, its shafts softer toward the floor; the far floor, lit by the
  // colours alone.
  // (No shafts where neither the sky nor the band shows: the floor's middle,
  // or past where the colours fade out; nor straight up or down.)
  bool lit = coloured && (skySide > 0.0 || b > 0.0) && (d.x != 0.0 || d.z != 0.0);
  float level = soft >= 0.999 || !lit ? -1.0 : mix(6.0 * soft, 6.0, 0.15 * (1.0 - skySide));
  float n = shafts(d, level);
  vec3 rgb = c * n;
  rgb *= rgb;
  if (skySide < 1.0) {
    vec3 far = c * farGain;
    far *= far * (farGain > 0.0001 ? gridShade(p, dx, dy) : 0.0);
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

  // In theatre the shafts fade out, leaving a smooth gradient in the 8-bit eye image.
  if (bright < 1.0 && coloured && (skySide > 0.0 || b > 0.0))
    rgb = dithered(rgb, gl_FragCoord.xy, 1.0);

  // Stars, fading in over the first 5.7° above the horizon.
  float starsUp = clamp(10.0 * d.y, 0.0, 1.0);
  if (starsUp > 0.0) rgb += (starsUp * starsUp) * stars(d, length(abs(ddx) + abs(ddy)));

  // The near floor's tiles, over everything: dark, lit by the room's light
  // all around, the screen's and a little of the colours they reflect.
  if (tiled) {
    float coverage, edgeShade;
    FloorTile t = tileAt(p, dx, dy, coverage, edgeShade);
    if (coverage > 0.0)
      rgb = mix(rgb, tileLight(a, d, t, p, int(e.position.w), k) * edgeShade,
                coverage * (1.0 - skySide));
  }
  fragColor = vec4(rgb, 1.0);
}
