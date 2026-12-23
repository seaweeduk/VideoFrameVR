#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// Afterglow's stars (SceneRenderer::drawAfterglow), out once a picture is
// open and the sky has gone black: kAfterglowStars small soft discs, each
// two triangles facing the eye, placed and lit by its number alone, so
// they stay where they are. Few, most of them faint, none near the horizon,
// where its light would drown them.

#include "common.glsl"

struct AfterglowStarsDraw {
  vec4 light;  // rgb: the brightest star's light, linear
};
DECLARE_PUSH(AfterglowStarsDraw)

layout(location = 0) out vec2 vPlace;  // across the disc, -1 to 1
layout(location = 1) out vec3 vLight;

const vec2 kCorner[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(-1, 1), vec2(1, -1), vec2(1, 1));
const float kFar = 50.0;  // meters: inside the clip planes
// The lowest star, and how high the stars are at full light (sines of
// elevation).
const float kLowest = 0.07, kClear = 0.3;
// A star's half width: the faintest's and how much more the brightest's
// (radians; 0.055 and 0.12 degrees).
const float kSmall = 0.00096, kGrow = 0.0011;

float hash(uint n) {
  n = (n ^ 61u) ^ (n >> 16);
  n *= 9u;
  n ^= n >> 4;
  n *= 0x27d4eb2du;
  n ^= n >> 15;
  return float(n & 0xffffffu) / 16777216.0;
}

void main() {
  uint star = uint(gl_VertexIndex / 6) * 4u + 17u;
  float up = mix(kLowest, 1.0, hash(star));
  float around = 2.0 * PI * hash(star + 1u);
  float level = sqrt(1.0 - up * up);
  vec3 d = vec3(level * sin(around), up, -level * cos(around));
  // One in ten is bright, most are faint; the bright ones a little larger.
  float m = hash(star + 2u);
  m *= m * m;
  float bright = 0.06 + 0.94 * m * m;
  vec3 tint = mix(vec3(1.0, 0.86, 0.72), vec3(0.76, 0.86, 1.0), hash(star + 3u));

  vec3 right = normalize(vec3(-d.z, 0.0, d.x) + vec3(1e-5, 0.0, 0.0));
  vec3 over = cross(right, d);
  vec2 c = kCorner[gl_VertexIndex % 6];
  vec2 at = c * (kSmall + kGrow * m);
  vPlace = c;
  vLight = pc.draw.light.rgb * tint * (bright * smoothstep(kLowest, kClear, up));
  EyeData e = currentEye();
  gl_Position = eyeClip(e, e.position.xyz + kFar * (d + at.x * right + at.y * over));
}
