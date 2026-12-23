#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// One of Afterglow's stars (afterglow_stars.vert): a soft disc, brightest
// in the middle and gone at its edge, added over the sky.

layout(location = 0) in vec2 vPlace;
layout(location = 1) in vec3 vLight;
layout(location = 0) out vec4 fragColor;

void main() {
  float a = max(1.0 - dot(vPlace, vPlace), 0.0);
  fragColor = vec4(vLight * (a * a), 0.0);
}
