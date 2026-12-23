#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(early_fragment_tests) in;
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;
  vec4 picture;
  vec4 screen;
  vec4 eye;
} pc;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vLight;
layout(location = 2) in float vCutout;
layout(location = 3) in vec3 vPool;
layout(location = 4) in vec3 vRay;
layout(location = 0) out vec4 outColor;

const vec4 kWaves = vec4(12, 396, 256, 256), kFloor = vec4(284, 388, 288, 768), kMirror = vec4(4, 3896, 480, 160);
const vec2 kPool = vec2(3.9, 13.9);
const float kDepth = 1.35;

vec3 waves(vec2 p, float lod) {
  return textureLod(atlas, (kWaves.xy + fract(p) * kWaves.zw) / 4096.0, lod).rgb;
}

vec4 water() {
  vec2 at = vPool.xy * kPool;
  float range = length(vRay);
  vec3 ray = vRay / range;
  vec2 heading = ray.xz;
  float lod = clamp(log2(range * 0.16), 0.0, 4.0);
  float t = pc.eye.w;
  vec2 a = waves(at * 0.36 + t * vec2(5.0, 3.0), lod).rg - 0.5;
  vec2 b = waves(at.yx * 0.23 + t * vec2(-3.0, 4.0), lod).gr - 0.5;
  vec2 c = waves(at * 0.83 + t * vec2(6.0, -4.0), lod).rg - 0.5;
  vec2 slope = (a + b) * 0.13 + c * 0.07;

  float cosine = clamp(dot(slope, heading) - ray.y, 0.02, 1.0);
  float edge = 1.0 - cosine;
  float edge2 = edge * edge;
  float fresnel = 0.02 + 0.98 * edge2 * edge2 * edge;

  float turn = ray.y - dot(slope, heading);
  vec2 aside = heading + 2.0 * turn * slope;
  float up = max(ray.y - 2.0 * turn, 0.0);
  vec2 seen = vec2((degrees(atan(aside.x, -aside.y)) - 20.0) / 140.0, 1.0 - degrees(asin(min(up, 1.0))) / 60.0);
  vec3 sky = 0.25 * textureLod(atlas, (kMirror.xy + clamp(seen, 0.004, 0.996) * kMirror.zw) / 4096.0, 0.0).rgb
           + vec3(0.17, 0.105, 0.058) * exp2(-up * 34.0);

  vec2 across = heading * (1.0 / 1.33) - slope * 0.55;
  vec2 drift = across / sqrt(max(1.0 - dot(heading, heading) / 1.77, 0.2));
  vec2 hit = at + drift * kDepth;
  float over = max(hit.x - kPool.x, 0.0);
  float wall = over / max(drift.x, 0.01);
  hit = at + drift * (kDepth - wall);
  vec2 uv = vec2(min(hit.x, kPool.x) + min(wall, kDepth), hit.y) / vec2(kPool.x + kDepth, kPool.y);
  vec3 basin = 2.0 * textureLod(atlas, (kFloor.xy + clamp(uv, 0.002, 0.998) * kFloor.zw) / 4096.0, 0.0).rgb;
  float web = waves(hit * 0.40 + t * vec2(-4.0, 5.0), lod * 0.5).b + waves(hit.yx * 0.31 + t * vec2(3.0, 5.0), lod * 0.5).b;
  basin *= 0.55 + 0.90 * web;

  vec3 color = mix(basin * 0.56, sky, fresnel);
  vec2 rim = vec2(kPool.x - at.x, at.y);
  vec2 cover = clamp(rim / max(fwidth(at), vec2(1e-4)), 0.0, 1.0);
  float alpha = cover.x * cover.y;
  return vec4(color * alpha, alpha);
}

void main() {
  if (vPool.z > 0.5) {
    outColor = water();
    return;
  }
  vec4 texel = texture(atlas, vUV);
  outColor = vec4(texel.rgb * vLight.rgb, vLight.a + vCutout * texel.a);
}
