// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The surround draw's block, shared by surround.vert and surround.frag.

#include "video.glsl"

struct SurroundDraw {
  // xyz: columns of the rotation from local space into the picture's axes;
  // w: the colour balance's red, green and blue gains minus 1 (balanced()).
  vec4 toPicture0;
  vec4 toPicture1;
  vec4 toPicture2;
  vec4 params;  // x fisheye field of view (radians), y zoom (> 1 magnifies); zw Kr, Kb (kYuv)
  vec4 adjust;  // brightness, contrast, saturation (-1..1), w sharpening strength (0 = off)
  // Green screen: x = how green is cut away, y = half its soft edge, z =
  // spill removal 0..2, w = shrink: how many texels the cut reaches past
  // what looks green. A flat background's colour key: x, y its cut and
  // soft edge (colourAlpha()), zw the part of its mask's image the frame's
  // mask fills.
  vec4 chroma;
  vec4 alpha;   // packed alpha: xy = each eye's mask size, in parts of the frame;
                // zw the chroma lookup's offset (kYuv)
  uvec4 mode;   // x projection: 0 = 180, 1 = 360, 2 = fisheye, 3 = equi-angular
                // cubemap, 4 = cubemap turned to a 2x3 grid; y flags (video.glsl);
                // z footprint taps per side at most (footprintSample); w opacity
                // percent
  vec4 yuv;     // kYuv: the planes' range (videoTap)
};
DECLARE_PUSH(SurroundDraw)
uint drawFlags() { return pc.draw.mode.y; }

// The view ray through ndc (-1..1 across the viewport) in the picture's
// axes, not normalised; the top row (ndc.y = -1) looks along the upper edge
// of the field of view. Affine in ndc.
vec3 viewRay(EyeData e, vec2 ndc) {
  vec2 t = ndc * 0.5 + 0.5;
  float zoom = pc.draw.params.y;
  vec3 ray = vec3(mix(e.tangents.x, e.tangents.y, t.x) / zoom,
                  mix(e.tangents.w, e.tangents.z, t.y) / zoom, -1.0);
  mat3 toPicture = mat3(pc.draw.toPicture0.xyz, pc.draw.toPicture1.xyz, pc.draw.toPicture2.xyz);
  return toPicture * rotateByQuat(e.orientation, ray);
}
