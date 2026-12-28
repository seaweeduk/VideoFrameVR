#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// A quad given as four corners in local space, drawn as a triangle strip:
// the pointer's beam, dot or target ring, a screen corner's handle.

#include "pointer.glsl"

layout(location = 0) out vec2 vLocal;  // -1..1 across the quad

void main() {
  vLocal = vec2((gl_VertexIndex & 1) == 1 ? 1.0 : -1.0, gl_VertexIndex >= 2 ? 1.0 : -1.0);
  gl_Position = eyeClip(currentEye(), pc.draw.corners[gl_VertexIndex].xyz);
  if ((pc.draw.mode.x & kPointerTreehouse) != 0u) gl_Position.z = (gl_Position.w - 0.25) * 1.000834;
}
