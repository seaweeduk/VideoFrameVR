#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// Afterglow's sky and floor in one pixel: the light afterglow.vert worked
// out at the corners around it, the pool on the floor around the person,
// which is too near to blend, and the dither to the 8-bit eye images.
// Behind everything else. A picture's light is drawn over it
// (afterglow_light.frag).

#include "afterglow.glsl"

layout(location = 0) in vec3 vLight;
layout(location = 1) in vec3 vRay;
layout(location = 0) out vec4 fragColor;

// The pool around the person: 1 / its radius² at half its light (m).
const float kPool = 1.0 / 9.0;

void main() {
  AfterglowDraw a = pc.draw;
  vec3 rgb = vLight;
  float height = a.zenith.w;
  if (a.pool.w > 0.0 && vRay.y < 0.0 && height > 0.0) {
    vec2 off = a.person.xy + vRay.xz * (height / max(-vRay.y, 1e-4 * length(vRay)));
    rgb += exp2(-kPool * dot(off, off)) * a.pool.rgb;
  }

  fragColor = vec4(dithered(rgb, gl_FragCoord.xy), 1.0);
}
