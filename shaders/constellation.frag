#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#include "constellation.glsl"

layout(location = 0) in vec2 uv;
layout(location = 1) flat in vec4 light;
layout(location = 0) out vec4 color;

vec3 enamel(float t, float land) {
  vec2 offset = vec2(22.0 / 72.0, 0);
  vec2 d = vec2(length(uv + offset), length(uv - offset)) - 1.0;
  float edge = play(uv * 72.0);
  float aa = max(fwidth(uv.x), 0.006);
  vec2 disk = 1.0 - smoothstep(vec2(-aa), vec2(aa), d);
  float mask = smoothstep(-aa * 72.0, aa * 72.0, edge);
  vec3 blue = vec3(0.075, 0.235, 0.97), green = vec3(0.012, 0.67, 0.37);
  vec3 mint = vec3(0.48, 1.0, 0.84);
  vec3 glass = mix(blue, green, step(d.y, d.x));
  glass = mix(glass, mint, disk.x * disk.y);
  float face = max(disk.x, disk.y) * mask;
  float distance = min(abs(d.x), abs(d.y));
  float rim = exp2(-26.0 * distance) * (1.0 - smoothstep(0.035, 0.09, distance));
  float bevel = exp2(-0.66 * abs(edge));
  // A reflection moves across the curved edges just as the tip catches.
  float x = uv.x - 0.41 * uv.y - (t - 3.10) * 3.85;
  float shine = exp2(-6.0 * x * x);
  float glow = (0.2 + 0.35 * shine) * rim * mask + (0.34 + 0.48 * shine) * bevel;
  float body = mix(0.19 + 0.07 * uv.y + 0.08 * shine, 0.92, land);
  return glass * (face * body + glow * (1.0 - land));
}

void main() {
  if (light.w < 0.0) {
    color = vec4(enamel(light.x, light.z) * light.y, 0);
    return;
  }
  float r = dot(uv, uv);
  float intensity = mix(exp2(-34.0 * r), exp2(-7.0 * r), light.w);
  // Zero coverage adds radiance without dimming the other sparks.
  color = vec4(light.rgb * intensity, 0.0);
}
