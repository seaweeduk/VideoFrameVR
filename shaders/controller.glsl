// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// A controller part's draw block, shared by controller.vert and
// controller.frag. Its eye data is one cell's: the eye's view through the
// part of its image the controller is in (ControllerPass). In this pass
// area.xyz and stereo.xyz point towards the two halves of the sampled video;
// viewer.rgb and camera.rgb hold their colours.

#include "common.glsl"

struct ControllerDraw {
  vec4 model0;  // rows of the part's matrix: its vertices to local space
  vec4 model1;
  vec4 model2;
  vec4 baseColor;    // linear, times the texture's
  vec4 material;     // x roughness, y metalness; z, w the cell's near and far planes
  vec4 lightCentre;  // the menu as a light, local space: its middle; w half its width
  vec4 lightRight;   // unit, along its width; w half its height
  vec4 lightUp;      // unit, along its height
  vec4 mode;         // x: textured; yzw: panel radiance
};
DECLARE_PUSH(ControllerDraw)
