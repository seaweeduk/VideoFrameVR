#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vLight;
layout(location = 2) in vec3 vMoon;
layout(location = 0) out vec4 outColor;

void main() {
  vec4 texel = texture(atlas, vUV);
  // Clouds and land are what red shows. The sea keeps a trace.
  float moonlit = max(dot(texel.rgb, vec3(1.15, 0.35, -0.42)), 0.09 * texel.b);
  vec3 color = texel.rgb * vLight.w + texel.a * vLight.rgb + moonlit * vMoon;
  outColor = vec4(max(color - 0.001, 0.0), 1.0);
}
