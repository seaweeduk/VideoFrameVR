#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// The screen's light on the near floor (ScreenLight), as SteamVR works it
// out with linearly transformed cosines (Heitz, Dupuy, Hill and Neubelt,
// "Real-Time Polygonal-Light Shading with Linearly Transformed Cosines",
// SIGGRAPH 2016): for each texel of a light map, the light of the screen's
// rectangle (or its three sections, when curved) on the floor point the
// texel stands for, from its blurred picture at the blur level the light's
// spread asks for. Diffuse: one map shared by the eyes, over SteamVR's grid
// of 20 m; specular: one texel per tile for each eye, through the tile's
// normal and roughness and the LTC tables. SteamVR's own steps, from its
// shaders distort_geom_ltc_diff_ps and distort_geom_ltc_spec_ps.

#include "common.glsl"
#include "floor_tiles.glsl"
#include "screen_light.glsl"

layout(push_constant) uniform Push {
  // The screen's corners: the top edge's then the bottom edge's, left to
  // right, `sections` + 1 of each, in the floor's coordinates.
  vec4 top[4];
  vec4 bottom[4];
  vec4 eye;          // xyz: the eye in the same coordinates
  vec4 corner;       // diffuse: xy the map part's first texel's corner (floor x, z); zw its
                     // first texel in SteamVR's whole map
  ivec4 mode;        // x: 1 specular; y: sections; zw: the map's first texel in the image
} pc;

layout(set = 0, binding = 0) uniform sampler2D picture;  // the screen's blurred picture, its 7 levels
layout(set = 0, binding = 1) uniform sampler2D tables;   // LTC 1 then LTC 2, 64 x 64 each, side by side
layout(location = 0) out vec4 fragColor;

const float kSpecularColour = 0.10881882;  // 0.5 * theaterModeReflection 0.5 ^ 2.2

// An edge's share of the integral, SteamVR's fit.
float edgeWeight(vec3 a, vec3 b) {
  float x = dot(a, b);
  float y = abs(x);
  float k = (0.854398489 + (0.496515512 + 0.0145206004 * y) * y) / (3.41759396 + (4.16167259 + y) * y);
  return x > 0.0 ? k : 0.5 * inversesqrt(1.0 - x * x) - k;
}

// The light of one section, corners q (from the receiver), its part of the
// picture from u0 to u1; xf: into the lobe's cosine space, back: out of it.
vec3 section(vec3 q0, vec3 q1, vec3 q2, vec3 q3, mat3 xf, mat3 back, float u0, float u1) {
  vec3 edgeU = q1 - q0, edgeW = q3 - q0;
  vec3 plane = cross(edgeU, edgeW);
  float side = dot(q0, plane);
  if (side <= 0.0) return vec3(0.0);  // seen from its back: no light, as form gives
  vec3 d0 = normalize(q0 * xf), d1 = normalize(q1 * xf), d2 = normalize(q2 * xf),
       d3 = normalize(q3 * xf);
  float w01 = edgeWeight(d0, d1), w12 = edgeWeight(d1, d2), w23 = edgeWeight(d2, d3),
        w30 = edgeWeight(d3, d0);
  vec3 s = cross(d1, d0 * -w01 + d2 * w12) + cross(d3, d0 * w30 + d2 * -w23);
  float l2 = dot(s, s);
  float inverse = inversesqrt(l2);
  float l = l2 * inverse;
  vec3 dir = s * (inverse * sign(side));
  float form = l * clamp((dir.z + l) / (1.0 + l), 0.0, 1.0) * max(0.0, sign(side));
  // Where the light's middle ray meets the screen, and how blurred its
  // picture is there (SteamVR's level, one less for a capture half the
  // size of its 512).
  vec3 ray = dir * back;
  vec3 n = normalize(plane);
  float t = dot(n, q0) / dot(n, ray);
  vec3 hit = ray * t - q0;
  vec2 lengths = vec2(length(edgeU), length(edgeW));
  vec2 local = vec2(dot(edgeU, hit), dot(edgeW, hit)) / (lengths * lengths);
  float lod = log2(t * inversesqrt(lengths.x * lengths.y / (u1 - u0))) + 8.0;
  vec2 uv = mix(vec2(u0, 0.0), vec2(u1, 1.0), local);
  return textureLod(picture, uv, lod).rgb * form;
}

void main() {
  ivec2 texel = ivec2(gl_FragCoord.xy) - pc.mode.zw;
  vec3 receiver, normal = vec3(0.0, 1.0, 0.0), view;
  vec2 lut = vec2(0.0);
  if (pc.mode.x == 0) {
    // SteamVR's grid; black past its edges.
    ivec2 whole = texel + ivec2(pc.corner.zw);
    if (any(lessThan(whole, ivec2(0))) || any(greaterThanEqual(whole, ivec2(512)))) {
      fragColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    vec2 xz = pc.corner.xy + (vec2(texel) + 0.5) * kDiffuseTexel;
    // Past the tiles and the texels their bilinear reads reach: never read
    // (aurora.frag).
    if (dot(xz, xz) > (kTileRadius + 2.0 * kDiffuseTexel) * (kTileRadius + 2.0 * kDiffuseTexel)) {
      fragColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    receiver = vec3(xz.x, 0.0, xz.y);
    view = normalize(pc.eye.xyz - receiver);
  } else {
    // The tile's texel: its normal and roughness as SteamVR stores them
    // (8 bits a channel, the clear colour where there is no tile).
    ivec2 index = texel - ivec2(int(kSpecularHalf));
    vec2 p = vec2(index) * kTilePitch;
    // Past the tiles: never read (aurora.frag).
    if (dot(p, p) > (kTileRadius + kTilePitch) * (kTileRadius + kTilePitch)) {
      fragColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    receiver = vec3(p.x, 0.0, p.y);
    FloorTile t = floorTile(index);
    vec4 stored = vec4(0.5, 0.5, 1.0, 1.0);
    if (t.halfSize > 0.0)
      stored = vec4(100.0 * t.normal.x + 0.5, 100.0 * t.normal.z + 0.5, t.normal.y,
                    mix(0.2, 1.0, 0.1));
    stored = round(clamp(stored, 0.0, 1.0) * 255.0) / 255.0;
    normal = vec3((stored.r - 0.5) * 0.01, stored.b, (stored.g - 0.5) * 0.01);
    view = normalize(pc.eye.xyz - receiver);
    lut = vec2(stored.a, sqrt(1.0 - max(0.0, dot(normal, view)))) * 0.984375 + 0.0078125;
  }
  vec3 tangent = view - normal * dot(normal, view);
  tangent = dot(tangent, tangent) > 0.0 ? normalize(tangent) : vec3(1.0, 0.0, 0.0);
  mat3 basis = mat3(tangent, cross(normal, tangent), normal);
  mat3 xf = basis, back = transpose(basis);
  vec3 gain = vec3(1.81818175);
  if (pc.mode.x != 0) {
    vec4 m = texture(tables, vec2(lut.x * 0.5, lut.y));
    vec4 g = texture(tables, vec2(lut.x * 0.5 + 0.5, lut.y));
    xf = basis * mat3(vec3(m.x, 0.0, m.z), vec3(0.0, 1.0, 0.0), vec3(m.y, 0.0, m.w));
    vec4 inv = m / (m.x * m.w - m.y * m.z);
    back = mat3(vec3(inv.w, 0.0, -inv.z), vec3(0.0, 1.0, 0.0), vec3(-inv.y, 0.0, inv.x)) * transpose(basis);
    gain = vec3(mix(g.g, g.r, kSpecularColour));
  }
  int sections = pc.mode.y;
  vec3 light = vec3(0.0);
  for (int i = 0; i < sections; ++i)
    light += section(pc.top[i].xyz - receiver, pc.top[i + 1].xyz - receiver,
                     pc.bottom[i + 1].xyz - receiver, pc.bottom[i].xyz - receiver, xf, back,
                     float(i) / float(sections), float(i + 1) / float(sections));
  fragColor = vec4(light * gain, 1.0);
}
