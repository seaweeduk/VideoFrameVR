#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only
#extension GL_GOOGLE_include_directive : require

#include "treehouse.glsl"

layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform mediump sampler2D atlas;
layout(set = 0, binding = 1) uniform mediump sampler2D film;
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec2 vFilmUV;
layout(location = 2) in mediump vec4 vFilm;
layout(location = 3) in vec3 vHit;
layout(location = 4) in vec3 vGloss;
layout(location = 5) in vec3 vRail;
layout(location = 6) in mediump vec4 vDay;
layout(location = 7) in mediump vec4 vBoard;
layout(location = 8) in mediump float vAcross;
layout(location = 0) out vec4 outColor;

mediump vec3 picture(vec2 at) {
  vec2 uv = clamp(at * pc.capture.xy + pc.capture.zw, vec2(0.0157), vec2(0.2968));
  return textureLod(film, uv, 0.0).rgb;
}

// The film in the boards. Their slopes and dry patches break it up, and
// rough wood draws it out along the view.
mediump vec3 reflection(float wet) {
  float slope = clamp(-0.19 * vAcross, -0.14, 0.14);
  vec2 at = vHit.xy / vHit.z;
  at.y -= slope * vGloss.z;
  float rough = 0.62 - 0.43 * wet;
  vec2 soft = (0.02 + 1.3 * rough * rough) * vGloss.y * vec2(0.5, 1.0) + vec2(0.06, 0.0) * vGloss.y;
  vec2 inside = clamp((pc.picture.xy - abs(at - vec2(0.0, pc.picture.z))) / soft * 0.5 + 0.5, 0.0, 1.0);
  if (inside.x == 0.0 || inside.y == 0.0) return vec3(0);
  inside *= inside * (3.0 - 2.0 * inside);
  vec2 tap = clamp(soft * 0.375, 0.06 * pc.picture.xy, 0.375 * pc.picture.xy);
  mediump vec3 light = picture(at + tap) + picture(at - tap);
  light = max(mix(vec3(dot(light, vec3(0.2126, 0.7152, 0.0722))), light, 1.2), 0.0);
  vec2 rail = vRail.xy / vHit.z;
  rail.y -= slope * vRail.z;
  vec2 uv = clamp(rail, vec2(1), vec2(511, 191)) / vec2(textureSize(atlas, 0));
  float open = textureLod(atlas, uv, 0.0).a;
  return light * (0.5 * open * inside.x * inside.y * wet * max(0.0, vGloss.x));
}

mediump vec4 surface(vec2 uv) {
  // Keep neighbouring planks separate at grazing angles.
  return kDeck ? texture(atlas, uv, -1.6) : texture(atlas, uv);
}

void main() {
  // Roll off the join and the reflected light together at grazing angles.
  float board = 1.0;
  if (kDeck) {
    float width = mix(max(1.75, 6.0 + vHit.z), 11.5, vBoard.w);
    vec2 edge = (1.0 - abs(vBoard.xy)) * vec2(width, 55.0);
    edge.x -= 0.36 * vBoard.w;
    board = smoothstep(0.0, 1.0, min(edge.x, edge.y));
  }
  vec4 color = vec4(0);
  if (!kDark) {
    mediump vec4 lit = surface(vUV);
    color = kDeck ? vec4(lit.rgb * vDay.rgb, 1) : lit * vDay;
  }
  mediump vec4 dark = vec4(0);
  mediump vec3 light = vec3(0);
  if (!kLit) {
    dark = surface(vFilmUV);
    light = dark.rgb * vFilm.rgb;
  }
  if (kDeck && vHit.z < 0.0 && pc.picture.x > 0.0 && vGloss.x > 0.0) {
    float damp = kDark ? dark.a : kLit ? vDay.a : mix(dark.a, vDay.a, pc.picture.w);
    float wet = mix(0.20, damp, vBoard.z);
    if (!kDark || wet > 0.0) light += 11.0 * reflection(wet) * mix(0.22, 1.0, board);
  }
  if (!kDeck && !kEdges && !kSky) light += vGloss;
  if (!kLit) {
    // Down to exact black.
    float peak = max(max(light.r, light.g), light.b);
    float toe = 0.0011 / max(peak, 0.0011);
    toe = toe * toe * toe * (4.0 - 3.0 * toe);
    light *= max(1.0 - (kDark ? toe : toe * (1.0 - pc.picture.w)), 0.0);
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
    light += n * min(0.0003 + 0.05 * light, light);
  }
  color += vec4(light, kLit ? 0.0 : dark.a * (kDark ? 1.0 : 1.0 - vDay.a));
  if (kDeck) {
    float gap = mix(0.73 - 0.30 * pc.screen.x, 0.02, vBoard.w);
    color.rgb *= mix(gap, 1.0, board);
  }
  outColor = kDeck ? vec4(color.rgb, 1.0) : kEdges ? color * vFilm.a : color;
}
