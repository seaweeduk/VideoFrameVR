#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#include "fragment_size.glsl"

layout(push_constant) uniform Push {
  layout(offset = 112) vec4 gaze;  // pixels xy
} pc;
layout(location = 0) out vec4 outColor;

void main() {
  // One colour per rate: full green, up to 2×2 yellow, coarser untinted.
  ivec2 pixels = fragmentSize();
  int size = max(pixels.x, pixels.y);
  vec4 tint = size == 1 ? vec4(0.0, 1.0, 0.0, 0.28) : size == 2 ? vec4(1.0, 0.85, 0.0, 0.22) : vec4(0.0);
  vec2 p = gl_FragCoord.xy;
  vec2 d = abs(p - pc.gaze.xy);
  if (min(d.x, d.y) < 2.0 && max(d.x, d.y) < 16.0) {
    tint = vec4(1.0);
  }
  outColor = vec4(tint.rgb * tint.a, tint.a);
}
