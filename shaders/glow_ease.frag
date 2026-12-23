#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The picture's glow a step toward its capture (PictureGlow), texel for
// texel: each glow texel's 4 x 4 capture texels averaged (four bilinear
// taps between them), a little more saturated, so that dim mixed colours
// keep a colour, and softly compressed where bright, so that a bright
// picture lights the room only a little more than a dim one.

layout(push_constant) uniform Push {
  vec4 step;  // x: how far, 0 to 1; yz: one capture texel (uv); w: 1 in a room
} pc;

layout(set = 0, binding = 0) uniform sampler2D glow;     // the glow before
layout(set = 0, binding = 1) uniform sampler2D capture;  // four times its size, bilinear, clamped
layout(location = 0) out vec4 fragColor;

const float kSaturation = 1.3;
// The luminance at which the glow is half what it would be.
const float kKnee = 0.15;

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec2 d = pc.step.yz;
  vec2 uv = gl_FragCoord.xy * (4.0 * d);
  vec3 c = 0.25 * (textureLod(capture, uv - d, 0.0).rgb + textureLod(capture, uv + d, 0.0).rgb +
                   textureLod(capture, uv + vec2(d.x, -d.y), 0.0).rgb +
                   textureLod(capture, uv + vec2(-d.x, d.y), 0.0).rgb);
  if (pc.step.w == 0.0) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = max(mix(vec3(l), c, kSaturation), 0.0) / (1.0 + l / kKnee);
  }
  fragColor = vec4(mix(texelFetch(glow, at, 0).rgb, c, pc.step.x), 1.0);
}
