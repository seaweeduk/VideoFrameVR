#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

#include "common.glsl"

// The porch and the clearing in Snow Lodge.
precision highp float;
precision highp int;
layout(constant_id = 0) const bool kSnow = false;
layout(early_fragment_tests) in;
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;
  vec4 picture;
  vec4 screen;
  vec4 eye;
} pc;
layout(set = 0, binding = 0) uniform mediump sampler2D atlas;
layout(location = 0) centroid in vec2 vUV;
layout(location = 1) centroid in vec2 vLightUV;
layout(location = 2) in mediump vec3 vFilm;
layout(location = 3) in mediump vec3 vNight;
layout(location = 0) out vec4 outColor;

void main() {
  mediump vec3 albedo = kSnow ? vec3(0.762, 0.770, 0.778) : texture(atlas, vUV).rgb;
  mediump vec4 light = textureLod(atlas, vLightUV, 0.0);
  mediump float lamps = 2.4 * mix(0.022, 1.0, pc.screen.x);
  mediump vec3 color = albedo * (light.rgb * lamps + vFilm * (light.a * light.a) + vNight);
  outColor = vec4(kSnow ? dithered(color, gl_FragCoord.xy) : color, 1.0);
}
