#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// HdrPeak's measurement of an HDR frame (hdr_peak.h), from its two planes
// or (TP10) a Q10C frame's TP10 descriptors: each pixel takes the frame's
// texel in its cell of a grid over it and gives its light (mpv's sig_max:
// the brightest channel, reference whites) and that light's log.

#include "video.glsl"

uint drawFlags() { return 0u; }

#ifdef TP10
#define lumaTex tp10Bands[0]
#else
layout(set = 0, binding = 0) uniform sampler2D lumaTex;
#endif
layout(set = 0, binding = 1) uniform sampler2D chromaTex;

// HdrPeak's Push.
layout(push_constant) uniform Push {
  vec4 yuvRange;
  vec4 yuvMatrix;
  vec2 cells;   // the grid's, across and down
  vec2 offset;  // where in its cell the texel is taken (0..1)
  int hlg;      // HLG signals, not PQ
} u;

layout(location = 0) out vec2 result;

void main() {
  vec2 size = videoSize(lumaTex, chromaTex);
  vec2 p = (floor(gl_FragCoord.xy) + u.offset) / u.cells;
  p = (floor(p * size) + 0.5) / size;  // a texel's centre, as mpv draws it at 1:1
  vec3 e = videoDisplay(lumaTex, chromaTex, p, kSourcePlanes, u.yuvRange, u.yuvMatrix);
  // mpv's sig_max: the brightest channel's light (HLG's after its OOTF, which
  // mixes the channels).
  vec3 l = u.hlg != 0 ? hlgToLinear(e) : vec3(0.0);
  float light = u.hlg != 0 ? max(max(l.r, l.g), l.b) : pqToLinear(max(max(e.r, e.g), e.b));
  result = vec2(light, log(max(light, 1e-3)));
}
