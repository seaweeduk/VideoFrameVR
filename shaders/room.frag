#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vLight;
layout(location = 0) out vec4 outColor;

void main() {
  vec4 texel = texture(atlas, vUV);
  outColor = vec4(texel.rgb * vLight.w + texel.a * vLight.rgb, 1.0);
}
