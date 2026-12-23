#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Falling snow around Snow Lodge.
layout(location = 0) in vec2 vPlace;
layout(location = 1) in vec4 vLight;
layout(location = 0) out vec4 outColor;

void main() {
  float a = max(1.0 - dot(vPlace, vPlace), 0.0);
  outColor = vLight * (a * a * a);
}
