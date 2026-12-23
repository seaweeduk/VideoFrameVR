#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The porch and the clearing in Snow Lodge.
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
layout(location = 0) centroid out vec2 vUV;
layout(location = 1) centroid out vec2 vLightUV;
layout(location = 2) out vec3 vFilm;
layout(location = 3) out vec3 vNight;

void main() {
  gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
  vUV = aUV;
  vLightUV = (aLightUV.xy * 256.0 + aLightUV.zw) / 257.0;
  vec3 film = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
            + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
            + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
            + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
  vFilm = film / 0.18;
  vNight = aTint.rgb * aTint.rgb * (0.16 * mix(0.5, 1.0, pc.screen.x));
}
