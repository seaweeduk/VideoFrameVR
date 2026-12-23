#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The house in Hollywood Hills.
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;
  vec4 picture;
  vec4 screen;
  vec4 eye;
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aLightUV;
layout(location = 3) in vec4 aTop;
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aTint;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec2 vLightUV;
layout(location = 2) out vec3 vFilm;
layout(location = 3) out vec3 vNight;
layout(location = 4) out vec3 vHit;
layout(location = 5) out vec2 vMirror;

void main() {
  gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
  vUV = aUV;
  vLightUV = (aLightUV.xy * 256.0 + aLightUV.zw) / 257.0;
  float dark = 1.0 - pc.screen.x;
  vec3 film = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
            + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
            + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
            + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
  vFilm = film * (5.0 * dark);
  vNight = aTint.rgb * aTint.rgb * 0.16;
  vHit = vec3(0);
  vMirror = vec2(0);
  float code = aTint.a * 255.0;
  if (code > 32.0) {
    bool polished = code > 96.0;
    vec3 from = vec3(pc.eye.x, 2.0 * aPosition.y - pc.eye.y, pc.eye.z);
    vec3 ray = aPosition - from;
    vHit = vec3(from.xy * ray.z + ray.xy * (pc.screen.w - from.z), ray.z);
    float facing = ray.y * inversesqrt(max(dot(ray, ray), 1e-4));
    float edge = 1.0 - clamp(facing, 0.0, 1.0);
    float edge2 = edge * edge;
    float fresnel = 0.04 + 0.96 * edge2 * edge2 * edge;
    float reach = max(aPosition.z - pc.screen.w, 0.0);
    vMirror = polished ? vec2(0.45 * fresnel, 0.20 + 0.14 * reach) : vec2(0.50 * fresnel, 0.05 + 0.17 * reach);
    vMirror.x *= dark * smoothstep(0.0, 0.05, reach);
  }
}
