#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// Afterglow's horizon with a picture open and the room's own light gone
// (SceneRenderer::drawAfterglow): the line along the horizon and its glow,
// in the sky and mirrored in the floor, as afterglow.vert works them out,
// here for each pixel, over one triangle (background.vert) and only in the
// part of the view they reach and the screen doesn't cover. The rest of the
// view stays as it was cleared, black.

#include "afterglow.glsl"

layout(location = 0) in vec3 vRay;
layout(location = 0) out vec4 fragColor;

// The sky passes into the floor over this much below the horizon (a sine):
// afterglow.vert's first band there.
const float kEdge = 0.0015;

void main() {
  AfterglowDraw a = pc.draw;
  vec3 d = normalize(vRay);
  float floor_ = a.zenith.w > 0.0 ? clamp(-d.y / kEdge, 0.0, 1.0) : 0.0;
  fragColor = vec4(dithered(horizonLight(a, d, floor_), gl_FragCoord.xy), 1.0);
}
