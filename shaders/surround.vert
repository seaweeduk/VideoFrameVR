#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// One triangle covering the viewport, as fullscreen.vert, with the view ray
// through each corner for surround.frag's common modes. Up to its
// normalisation the ray is affine in the position on the screen, so
// interpolated it is each pixel's own ray, worked out three times a draw
// instead of once a pixel.

#include "surround.glsl"

layout(location = 0) out vec2 vNdc;
layout(location = 1) out vec3 vRay;

void main() {
  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
  vNdc = p;
  gl_Position = vec4(p, 0.0, 1.0);
  vRay = viewRay(currentEye(), p);
}
