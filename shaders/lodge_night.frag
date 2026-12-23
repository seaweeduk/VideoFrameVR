#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#ifdef FRAGMENT_SIZE
#include "fragment_size.glsl"
#endif

#include "common.glsl"

// Everything around the clearing in Snow Lodge.
layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vLight;
layout(location = 2) in float vCutout;
layout(location = 0) out vec4 outColor;

void main() {
#ifdef FRAGMENT_SIZE
  // Keeps the trees steady.
  vec4 texel = texture(atlas, vUV, 0.5 * vCutout * log2(float(fragmentSize().x)));
#else
  vec4 texel = texture(atlas, vUV);
#endif
  outColor = vec4(texel.rgb * vLight.rgb, vLight.a + vCutout * texel.a);
  if (vLight.a > 0.5) outColor.rgb = dithered(outColor.rgb, gl_FragCoord.xy);
}
