#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(push_constant) uniform Clear { vec4 color; } pc;
layout(location = 0) out vec4 outColor;

void main() {
  outColor = pc.color;
}
