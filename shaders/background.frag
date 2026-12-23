#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The room-fixed background: its cubemap seen along this pixel's ray (a
// cube lookup takes the ray as it is, unnormalised). Behind every flat
// video, so nothing else belongs here.

layout(set = 0, binding = 0) uniform samplerCube background;
layout(location = 0) in vec3 vRay;
layout(location = 0) out vec4 fragColor;

void main() {
  fragColor = vec4(texture(background, vRay).rgb, 1.0);
}
