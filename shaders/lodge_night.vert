#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Everything around the clearing in Snow Lodge.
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
layout(location = 2) in vec4 aTop;
layout(location = 3) in vec4 aPlace;
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aLight;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vLight;
layout(location = 2) out float vCutout;

void main() {
  vec3 position = aPosition + pc.eye.xyz * step(0.5, aPlace.x);
  gl_Position = pc.clipFromRoom * vec4(position, 1.0);
  vUV = aUV;
  float kind = aLight.a * 255.0;
  vec2 level = exp2((aPlace.yz * 255.0 - vec2(128.0, 224.0)) / vec2(8.0, 16.0));
  vec3 film = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
            + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
            + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
            + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
  vLight = vec4(aLight.rgb * aLight.rgb * (level.x * mix(0.5, 1.0, pc.screen.x)) + film * (level.y / 0.18),
                step(252.5, kind));
  vCutout = step(251.5, kind) * (1.0 - vLight.a);
}
