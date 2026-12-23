#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// The screen's light on the floor in Afterglow, the pool
// (PictureGlow::lightFloor): one texel for each corner of the pool's grid
// (afterglow_light.glsl), which the eye passes then draw
// (afterglow_light.vert). It is the same for both eyes, so it is worked out
// here, once a frame, and only when the glow or the screen has changed. The
// light of kLampsAcross x kLampsUp places on the screen, each in the colour
// the picture has there, is added up: each lamp's as its height over the
// floor and how far in front of it the place is, over the distance to the
// fourth.

#include "afterglow_light.glsl"

layout(set = 0, binding = 0) uniform sampler2D glow;  // PictureGlow's: trilinear, clamped
layout(location = 0) out vec4 fragColor;

// How much of the light that falls on the floor it gives back. A screen
// that is large for its height over the floor lights it less than in
// proportion, as a wall of light does: half as much at kPoolWide (the
// screen's area over that height squared).
const float kPool = 0.3;
const float kPoolWide = 2.0;
const int kLampsAcross = 12;
const int kLampsUp = 2;

void main() {
  float w = pc.draw.size.x, h = pc.draw.size.y, floorY = pc.draw.light.y;
  vec2 at = floor(gl_FragCoord.xy) / vec2(kPoolAcross, kPoolOut);
  vec3 centre = surface(0.0, 0.0);
  float scale = poolScale(centre);
  float side;
  vec3 p = poolPoint(at, centre, side);
  vec3 sum = vec3(0.0);
  for (int i = 0; i < kLampsAcross; ++i) {
    float u = (float(i) + 0.5) / float(kLampsAcross) - 0.5;
    float turn = pc.draw.size.w > 0.0 ? u * w / pc.draw.size.w : 0.0;
    vec4 facing = vec4(-sin(turn), 0.0, cos(turn), 0.0);
    vec3 normal = vec3(dot(pc.draw.pose0, facing), dot(pc.draw.pose1, facing), dot(pc.draw.pose2, facing));
    for (int j = 0; j < kLampsUp; ++j) {
      float t = (float(j) + 0.5) / float(kLampsUp) - 0.5;
      vec3 lamp = surface(u * w, t * h);
      vec3 to = p - lamp;
      float front = dot(normal, to);
      front = 0.5 * (front + sqrt(front * front + 0.01 * scale * scale));
      float far = dot(to, to);
      sum += textureLod(glow, vec2(0.5 + u, 0.5 - t), kGlowSmallest).rgb *
             (max(lamp.y - floorY, 0.0) * front / (far * far));
    }
  }
  // Gone at the grid's edges.
  float edge = (1.0 - smoothstep(0.8, 1.0, abs(side))) * (1.0 - smoothstep(0.75, 1.0, at.y)) *
               smoothstep(0.0, 0.15, at.y);
  float area = w * h;
  fragColor = vec4(sum * (kPool * edge * area / (float(kLampsAcross * kLampsUp) * (1.0 + area / (kPoolWide * scale * scale)))), 1.0);
}
