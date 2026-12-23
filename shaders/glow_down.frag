#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// One level of the picture's glow (PictureGlow) from a level twice its size:
// four bilinear samples three quarters of a source texel either way of the
// middle, which weigh the source's four nearest texels each way 1, 3, 3, 1.

layout(push_constant) uniform Push {
  vec4 step;  // xy: one source texel (uv); zw: 1 / the target's size
} pc;

layout(set = 0, binding = 0) uniform sampler2D source;  // one level, bilinear, clamped
layout(location = 0) out vec4 fragColor;

void main() {
  vec2 uv = gl_FragCoord.xy * pc.step.zw;
  vec2 d = 0.75 * pc.step.xy;
  vec3 c = textureLod(source, uv - d, 0.0).rgb + textureLod(source, uv + d, 0.0).rgb +
           textureLod(source, uv + vec2(d.x, -d.y), 0.0).rgb + textureLod(source, uv + vec2(-d.x, d.y), 0.0).rgb;
  fragColor = vec4(0.25 * c, 1.0);
}
