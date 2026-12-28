#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The cabin of Space station.
precision highp float;
precision highp int;
layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform mediump sampler2D atlas;
layout(location = 0) in vec4 vUV;
layout(location = 1) in mediump vec3 vLit;
layout(location = 2) in mediump vec3 vFilm;
layout(location = 3) in mediump vec3 vAccent;
layout(location = 4) in mediump vec3 vGleam;
layout(location = 5) in mediump vec3 vDaylight;
layout(location = 0) out vec4 outColor;

void main() {
  mediump vec4 light = textureLod(atlas, vUV.zw, 0.0);
  mediump vec3 diffuse = vLit * light.rgb + (vFilm * light.a + vAccent) * light.a;
  mediump vec3 gloss = vGleam * min(light.a * light.a * 24.0, 1.0)
                     + vDaylight * min(dot(light.rgb, vec3(4.0)), 1.0);
  mediump vec4 paint = texture(atlas, vUV.xy);
  outColor = vec4(max(diffuse * paint.rgb + gloss * paint.a - 0.0007, 0.0), 1.0);
}
