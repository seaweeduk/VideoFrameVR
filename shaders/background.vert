#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// The room-fixed background (SceneRenderer::drawSky): one triangle over the
// viewport, with the view ray through each corner in local space. The ray
// is linear across the triangle, so its interpolation is each pixel's ray.

#include "common.glsl"

layout(push_constant) uniform Push {
  EyeData eye;
} pc;
layout(location = 0) out vec3 vRay;

void main() {
  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
  vec2 t = p * 0.5 + 0.5;  // the top row (t.y = 0) looks along the upper edge of the view
  EyeData e = pc.eye;
  vRay = rotateByQuat(e.orientation, vec3(mix(e.tangents.x, e.tangents.y, t.x),
                                          mix(e.tangents.w, e.tangents.z, t.y), -1.0));
  gl_Position = vec4(p, 0.0, 1.0);
}
