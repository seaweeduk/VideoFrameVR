#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Everything outside the house in Hollywood Hills.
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
layout(location = 3) in vec4 aPlace;
layout(location = 4) in vec4 aPool;
layout(location = 5) in vec4 aLight;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vLight;
layout(location = 2) out float vCutout;
layout(location = 3) out vec3 vPool;
layout(location = 4) out vec3 vRay;

void main() {
  vec3 position = aPosition + pc.eye.xyz * step(0.5, aPlace.x);
  gl_Position = pc.clipFromRoom * vec4(position, 1.0);
  vUV = aUV;
  float kind = aLight.a * 255.0;
  vLight = vec4(aLight.rgb * aLight.rgb * exp2((aPlace.y * 255.0 - 128.0) / 8.0), step(252.5, kind));
  vCutout = step(251.5, kind) * (1.0 - vLight.a);
  vPool = vec3((aPool.xy * 256.0 + aPool.zw) / 257.0, step(254.0, kind));
  vRay = aPosition - pc.eye.xyz;
}
