#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// Afterglow (SceneRenderer::drawAfterglow, src/afterglow.h): a deep sky over
// a dark satin floor, and the light left after sunset on the horizon. With
// nothing open the light is the look's own, rose into violet, ahead: a wide
// dome over a core on the horizon whose long tail passes into it. With a
// picture open the sky is black and the light is a line along the horizon
// behind the screen with a short glow over it, in the picture's left's
// colour on the left and its right's on the right (afterglow.cpp), and the
// floor mirrors only part of it, so the horizon shows.
//
// All of it is smooth, so it is worked out here, at the corners of a sphere
// of triangles around the eye, kColumns around and kBands up and down,
// close together at the horizon, and only blended between them in each pixel
// (afterglow.frag): a pixel's own work is the pool and the dither. Once the
// room's own light has gone, only the part of the view that the horizon's
// light reaches is drawn, each pixel's light worked out for it
// (afterglow_horizon.frag).

#include "afterglow.glsl"

layout(location = 0) out vec3 vLight;  // linear, without the pool
layout(location = 1) out vec3 vRay;    // from the eye, local space (any length)

const int kColumns = 64;
const int kBands = 40;  // above the horizon; as many below
// Where the bands' edges are above the horizon (sines of elevation): the
// first kEven kStep apart, each of the rest kRatio times the one before, up
// to 1. The floor's light falls off steeply with the slope, and a blend
// between corners further apart than this is visibly brighter than it.
const int kEven = 4;
const float kStep = 0.0015;
const float kRatio = 1.15273;  // (1 / (kEven kStep))^(1 / (kBands - kEven))
const ivec2 kCorner[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));
const float kFar = 50.0;  // meters: inside the clip planes

void main() {
  int cell = gl_VertexIndex / 6;
  ivec2 corner = kCorner[gl_VertexIndex % 6];
  int column = cell % kColumns + corner.x;
  int row = cell / kColumns + corner.y - kBands;  // 0: the horizon
  int rows = abs(row);
  float up = rows <= kEven ? kStep * float(rows)
                           : min(float(kEven) * kStep * pow(kRatio, float(rows - kEven)), 1.0);
  if (rows == kBands) up = 1.0;
  if (row < 0) up = -up;
  float around = 2.0 * PI * float(column) / float(kColumns);
  float level = sqrt(max(1.0 - up * up, 0.0));
  vec3 d = vec3(level * sin(around), up, -level * cos(around));

  AfterglowDraw a = pc.draw;
  EyeData e = currentEye();
  // The horizon's own corners are the sky's.
  vLight = light(a, d, row < 0 && a.zenith.w > 0.0 ? 1.0 : 0.0);
  vRay = d;
  gl_Position = eyeClip(e, e.position.xyz + kFar * d);
}
