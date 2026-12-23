#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(early_fragment_tests) in;
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;
  vec4 picture;
  vec4 screen;
  vec4 eye;
} pc;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(set = 0, binding = 1) uniform sampler2D film;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec2 vLightUV;
layout(location = 2) in vec3 vFilm;
layout(location = 3) in vec3 vNight;
layout(location = 4) in vec3 vHit;
layout(location = 5) in vec2 vMirror;
layout(location = 0) out vec4 outColor;

// The lamps are never quite off: they still mark the way during a film.
const float kPath = 0.022;

vec3 picture(vec2 at) {
  vec2 uv = clamp(at * pc.capture.xy + pc.capture.zw, vec2(0.0157), vec2(0.2968));
  return textureLod(film, uv, 0.0).rgb;
}

vec3 reflection() {
  vec2 at = vHit.xy / vHit.z;
  vec2 soft = vMirror.y * vec2(1.0, 1.7);
  vec2 inside = clamp((pc.picture.xy - abs(at - vec2(0.0, pc.picture.z))) / soft * 0.5 + 0.5, 0.0, 1.0);
  float cover = inside.x * inside.x * (3.0 - 2.0 * inside.x) * inside.y * inside.y * (3.0 - 2.0 * inside.y);
  if (cover == 0.0) return vec3(0);
  vec2 tap = max(soft * 0.55, 0.1 * pc.picture.xy);
  vec3 light = picture(at + vec2(tap.x, tap.y * 0.4)) + picture(at + vec2(-tap.x, -tap.y * 0.4))
             + picture(at + vec2(-tap.x * 0.4, tap.y)) + picture(at + vec2(tap.x * 0.4, -tap.y));
  return light * (0.25 * cover * vMirror.x);
}

void main() {
  vec3 albedo = texture(atlas, vUV).rgb;
  vec4 light = textureLod(atlas, vLightUV, 0.0);
  vec3 color = albedo * (light.rgb * (2.4 * mix(kPath, 1.0, pc.screen.x)) + vFilm * (light.a * light.a) + vNight);
  if (vMirror.x > 0.0 && vHit.z < 0.0) {
    color += reflection();
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    color = max(color + (n - 0.5) * max(vec3(0.000303), 0.00714 * sqrt(color)), 0.0);
  }
  outColor = vec4(color, 1.0);
}
