#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// One pass of the blur down the screen's picture (ScreenLight), SteamVR's:
// nine taps along one axis, as five bilinear samples of one level, in
// linear light. Across: into an image of the same size; down: into one of
// half the size each way, the next level.

layout(push_constant) uniform Push {
  vec4 step;  // xy: one source texel along the blurred axis (uv); zw: 1 / the target's size
} pc;

layout(set = 0, binding = 0) uniform sampler2D source;  // one level, bilinear, clamped
layout(location = 0) out vec4 fragColor;

void main() {
  vec2 uv = gl_FragCoord.xy * pc.step.zw;
  vec2 d = pc.step.xy;
  vec3 c = 0.227027029 * textureLod(source, uv, 0.0).rgb +
           0.316216230 * (textureLod(source, uv - 1.38461542 * d, 0.0).rgb +
                          textureLod(source, uv + 1.38461542 * d, 0.0).rgb) +
           0.0702702701 * (textureLod(source, uv - 3.23076916 * d, 0.0).rgb +
                           textureLod(source, uv + 3.23076916 * d, 0.0).rgb);
  fragColor = vec4(c, 1.0);
}
