#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Falling snow around Snow Lodge. The phase wraps after 128 s, so each speed
// here must be a whole number. The porch and the lanterns match the room's.
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;
  vec4 picture;
  vec4 room;
  vec4 eye;
} pc;

layout(location = 0) out vec2 vPlace;
layout(location = 1) out vec4 vLight;

const float kTurn = 6.2831853;
const vec3 kLow = vec3(-9.0, -1.8, -12.2), kSize = vec3(18.0, 7.0, 14.0);
const vec2 kEaves = vec2(4.7, -2.9);

uvec4 pcg(uvec4 v) {
  v = v * 1664525u + 1013904223u;
  v += v.yzxy * v.wxyz;
  v ^= v >> 16u;
  v += v.yzxy * v.wxyz;
  return v;
}

void main() {
  uint flake = uint(gl_VertexIndex) / 6u, vertex = uint(gl_VertexIndex) % 6u;
  uint corner = vertex < 3u ? vertex : 6u - vertex;
  vPlace = vec2((corner & 1u) == 1u ? 1.0 : -1.0, corner >= 2u ? 1.0 : -1.0);

  vec4 a = vec4(pcg(uvec4(flake, 1u, 2u, 3u)) >> 8u) / 16777216.0;
  vec4 b = vec4(pcg(uvec4(flake, 5u, 6u, 7u)) >> 8u) / 16777216.0;
  float phase = pc.eye.w;
  float height = fract(a.y - floor(5.0 + 3.0 * a.w) * phase);
  vec3 at = kLow + kSize * vec3(a.x, height, a.z);
  at.xz += 0.22 * sin(kTurn * (floor(vec2(8.0) + 5.0 * b.xy) * phase + b.zw));

  vec3 toEye = pc.eye.xyz - at;
  float range = length(toEye);
  float open = max(abs(at.x) - kEaves.x, kEaves.y - at.z);
  float shown = pc.picture.w * smoothstep(1.6, 2.8, range) * smoothstep(0.0, 0.4, open)
              * (1.0 - smoothstep(0.88, 1.0, height));
  toEye /= range;
  float size = mix(0.002, 0.0075, b.x * b.x);
  vec3 ahead = vec3(pc.clipFromRoom[0].w, pc.clipFromRoom[1].w, pc.clipFromRoom[2].w);
  float drawn = max(size, range * mix(0.0027, 0.0054, 1.0 - smoothstep(0.87, 0.94, -dot(toEye, ahead))));
  shown *= size * size / (drawn * drawn);

  vec3 porch = vec3(max(abs(at.x) - 4.0, 0.0), at.y - 1.2, at.z + 2.7);
  float row = at.x > 1.0 ? 4.9 : -2.7 - 0.7 * max(-6.0 - at.z, 0.0);
  vec2 lantern = vec2(at.x - row, at.y + 0.9);
  float warm = 0.55 / (1.0 + 0.35 * dot(porch, porch)) + 1.1 / (1.0 + 0.6 * dot(lantern, lantern));
  vec3 light = vec3(0.19, 0.224, 0.28) * (1.0 - smoothstep(-1.0, 9.0, at.y)) + vec3(1.44, 1.04, 0.68) * (warm * sqrt(pc.room.x));
  vLight = vec4(light, 0.5) * shown;

  vec3 right = normalize(vec3(toEye.z + 1e-4, 0.0, -toEye.x));
  vec2 place = vPlace * drawn;
  gl_Position = shown > 0.002
      ? pc.clipFromRoom * vec4(at + right * place.x + cross(toEye, right) * place.y, 1.0)
      : vec4(0.0, 0.0, 2.0, 1.0);
}
