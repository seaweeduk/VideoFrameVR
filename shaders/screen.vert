#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// One quad for a flat screen, 64 for a screen bent around an upright axis.

#include "screen.glsl"

layout(location = 0) out vec2 vUV;

void main() {
  vec4 size = pc.draw.size;
  float segments = size.w > 0.0 ? 64.0 : 1.0;
  vec2 aPos = vec2(-0.5 + float(gl_VertexIndex >> 1) / segments, (gl_VertexIndex & 1) != 0 ? 0.5 : -0.5);
  vUV = vec2(aPos.x + 0.5, 0.5 - aPos.y);  // mpv stores frames top row first
  if ((pc.draw.mode.y & kFlip) != 0u) vUV.y = 1.0 - vUV.y;
  vec3 p;
  if (size.w > 0.0) {
    // Width is the arc length around an upright axis size.w behind the centre.
    float angle = aPos.x * size.x / size.w;
    p = vec3(size.w * sin(angle), aPos.y * size.y, size.w - size.z - size.w * cos(angle));
  } else {
    p = vec3(aPos.x * size.x, aPos.y * size.y, -size.z);
  }
  vec4 q = vec4(p, 1.0);
  gl_Position = eyeClip(currentEye(), vec3(dot(pc.draw.pose0, q), dot(pc.draw.pose1, q),
                                           dot(pc.draw.pose2, q)));
}
