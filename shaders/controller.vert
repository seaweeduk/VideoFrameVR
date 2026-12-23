#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// A rigid part of a controller's model (ControllerModel::Vertex).

#include "controller.glsl"

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;

layout(location = 0) out vec3 vPosition;  // local space
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec2 vUV;

void main() {
  vec4 p = vec4(aPosition, 1.0);
  vPosition = vec3(dot(pc.draw.model0, p), dot(pc.draw.model1, p), dot(pc.draw.model2, p));
  vNormal = vec3(dot(pc.draw.model0.xyz, aNormal), dot(pc.draw.model1.xyz, aNormal),
                 dot(pc.draw.model2.xyz, aNormal));
  vUV = aUV;
  gl_Position = eyeClip(currentEye(), vPosition);
  // Depth between the cell's own planes, close around the controller: the
  // scene's are too far apart for its small parts.
  float near = pc.draw.material.z, far = pc.draw.material.w;
  gl_Position.z = far * (gl_Position.w - near) / (far - near);
}
