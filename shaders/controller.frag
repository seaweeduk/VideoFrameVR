#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// A controller as the room would light it: the menu a soft light in front,
// a dim ceiling above and a darker floor below, all fixed in the room, so
// the highlights move over the controller as the hand turns it. Nothing
// else is lit by them.

#include "controller.glsl"

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec3 vPosition;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUV;
layout(location = 0) out vec4 fragColor;

// The room's light from a direction, but for the menu's (linear).
const vec3 kCeiling = vec3(0.32);
const vec3 kWalls = vec3(0.18);
const vec3 kFloor = vec3(0.075, 0.075, 0.075);
const float kSheen = 0.60;
const float kExposure = 1.10;

// `spread` (0..1) blurs it, as a rough surface's reflection does.
vec3 room(vec3 d, float spread) {
  float edge = mix(0.25, 1.0, spread);
  vec3 above = mix(kWalls, kCeiling, smoothstep(0.5 - edge, 0.5 + edge, d.y));
  EyeData eye = currentEye();
  vec3 video = eye.viewer.rgb * max(dot(d, eye.area.xyz), 0.0)
             + eye.camera.rgb * max(dot(d, eye.stereo.xyz), 0.0);
  return mix(kFloor, above, smoothstep(-edge, edge, d.y + 0.2)) + video;
}

// How much of the menu a cone around direction d from p sees, 0..1;
// `spread` is the cone's width, its radius per meter.
float menuSeen(vec3 p, vec3 d, float spread) {
  vec3 normal = cross(pc.draw.lightRight.xyz, pc.draw.lightUp.xyz);
  vec3 toCentre = pc.draw.lightCentre.xyz - p;
  float along = dot(d, normal);
  float t = dot(toCentre, normal) / along;
  if (abs(along) < 1e-4 || t <= 0.0) return 0.0;
  vec3 hit = d * t - toCentre;
  vec2 size = vec2(pc.draw.lightCentre.w, pc.draw.lightRight.w);
  vec2 outside = abs(vec2(dot(hit, pc.draw.lightRight.xyz), dot(hit, pc.draw.lightUp.xyz))) - size;
  float blur = max(t * spread, 1e-3);
  // A wide cone sees the menu as a small part of what it gathers.
  float part = min(1.0, size.x * size.y / ((size.x + 0.5 * blur) * (size.y + 0.5 * blur)));
  return part * (1.0 - smoothstep(-blur, blur, max(outside.x, outside.y)));
}

// How much of what it mirrors a surface sends to the eye, summed over its
// roughness's spread (Karis's fit, "Physically Based Shading on Mobile").
// A rough surface gains little at grazing angles, where a polished one
// becomes a mirror.
vec3 mirrorShare(vec3 f0, float roughness, float facing) {
  const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
  const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
  vec4 r = roughness * c0 + c1;
  float a = min(r.x * r.x, exp2(-9.28 * facing)) * r.x + r.y;
  vec2 share = vec2(-1.04, 1.04) * a + r.zw;
  return f0 * share.x + share.y;
}

void main() {
  vec4 base = pc.draw.baseColor;
  if (pc.draw.mode.x > 0.0) base *= texture(tex, vUV);
  float roughness = clamp(pc.draw.material.x, 0.08, 1.0);
  float metal = pc.draw.material.y;
  vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
  vec3 v = normalize(currentEye().position.xyz - vPosition);
  float facing = max(dot(n, v), 0.0);
  vec3 menuLight = pc.draw.mode.yzw;

  // Matte light: the room's from around the normal, the menu's by how much
  // of the surface's view it fills.
  vec3 toMenu = pc.draw.lightCentre.xyz - vPosition;
  float distance2 = dot(toMenu, toMenu);
  vec3 l = toMenu * inversesqrt(distance2);
  vec3 menuNormal = cross(pc.draw.lightRight.xyz, pc.draw.lightUp.xyz);
  float area = 4.0 * pc.draw.lightCentre.w * pc.draw.lightRight.w;
  float filled = area * abs(dot(l, menuNormal)) / (PI * distance2 + area);
  vec3 matte = room(n, 1.0) + menuLight * (filled * max(dot(n, l) * 0.8 + 0.2, 0.0));

  // Gloss: what the surface mirrors, blurred by its roughness, stronger at
  // grazing angles.
  vec3 r = reflect(-v, n);
  float spread = roughness * roughness;
  vec3 mirrored = room(r, spread) + menuLight * menuSeen(vPosition, r, 1.2 * spread);
  vec3 gloss = kSheen * mirrorShare(mix(vec3(0.04), base.rgb, metal), roughness, facing);

  vec3 lit = base.rgb * (1.0 - metal) * matte * (1.0 - gloss) + mirrored * gloss;
  fragColor = vec4(kExposure * lit, 1.0);
}
