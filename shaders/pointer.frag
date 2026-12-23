#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

#include "pointer.glsl"

layout(location = 0) in vec2 vLocal;
layout(location = 0) out vec4 fragColor;

// Fold the five points onto the right half of the top point. Its edge
// runs from the tip at y = 0.56 to the notch at (0.145, 0.20).
float starEdge(vec2 p) {
  p.x = abs(p.x);
  const vec2 a = vec2(-0.309017, -0.951057);  // 108 degrees from the top
  const vec2 b = vec2(0.809017, -0.587785);   // 36 degrees
  p -= 2.0 * max(dot(p, a), 0.0) * a;
  p.x = abs(p.x);
  p -= 2.0 * max(dot(p, b), 0.0) * b;
  return dot(vec2(abs(p.x), p.y - 0.56), vec2(0.928, 0.374));
}

void main() {
  vec4 c = pc.draw.color;
  if ((pc.draw.mode.x & (kPointerRing | kPointerStar)) != 0u) {
    // Outline both shapes so they stay visible on light upholstery.
    float r = length(vLocal);
    float w = max(0.001, 0.6 * fwidth(r));
    bool gold = (pc.draw.mode.x & kPointerStar) != 0u;
    bool ring = (pc.draw.mode.x & kPointerRing) != 0u;
    float d = ring ? abs(r - 0.80) - 0.075 : starEdge(vLocal);
    if (!gold) d = min(d, r - 0.135);
    vec4 ink = gold ? c : mix(c, vec4(c.a), 0.20);
    vec4 edge = vec4(0.009, 0.012, 0.017, 1.0) * (0.90 * c.a);
    c = mix(ink, edge, smoothstep(-w, w, d));
    c *= 1.0 - smoothstep(0.065 - w, 0.065 + w, d);
  }
  if ((pc.draw.mode.x & kPointerDot) != 0u) {
    // A dark rim, the outer 35% of the radius, keeps the dot clear on light panels.
    const float kRimFrom = 0.65;
    const vec3 kRimColor = vec3(0.025, 0.030, 0.037);  // charcoal, linear
    const float kRimAlpha = 0.93;
    float r = length(vLocal);
    float w = fwidth(r);
    vec4 rim = vec4(kRimColor, 1.0) * (kRimAlpha * c.a);
    c = mix(c, rim, smoothstep(kRimFrom - w, kRimFrom, r));
    c *= 1.0 - smoothstep(1.0 - w, 1.0, r);
  }
  if ((pc.draw.mode.x & kPointerBeam) != 0u) {
    // The first two corners are at the controller, the last two at the dot.
    float remaining = clamp(0.5 * (1.0 - vLocal.y), 0.0, 1.0);
    c *= pow(remaining, 1.5);
  }
  fragColor = c;
}
