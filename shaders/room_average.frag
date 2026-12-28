#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(set = 0, binding = 0) uniform sampler2DMS colour;
layout(set = 0, binding = 1) uniform sampler2DMS depth;
layout(location = 0) out vec4 outColor;

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  outColor = (texelFetch(colour, at, 0) + texelFetch(colour, at, 1) +
              texelFetch(colour, at, 2) + texelFetch(colour, at, 3)) * 0.25;
  // The recommended seat's star still needs the depth of the room.
  gl_FragDepth = texelFetch(depth, at, 0).r;
}
