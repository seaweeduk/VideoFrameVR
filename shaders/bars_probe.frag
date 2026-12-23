#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// BarsProbe's taps of a decoded frame mpv handed out (bars_probe.h): one
// fragment a tap, its luma above black as a share of the video's range, as
// decoded (no brightness or contrast, no tone curve). From the frame's two
// planes, (TP10) a Q10C frame's TP10 descriptors, or (YCBCR) a Q08C frame's
// one image (video.glsl). One draw a strip, one row of the image.

#include "video.glsl"

uint drawFlags() { return 0u; }

#ifdef YCBCR
// Both planes through the Y'CbCr sampler: g = Y.
layout(set = 0, binding = 0) uniform sampler2D lumaTex;
#define lumaAt(p) textureLod(lumaTex, p, 0.0).g
#else
layout(set = 0, binding = 1) uniform sampler2D chromaTex;
#ifdef TP10
#define lumaAt(p) tp10Luma(chromaTex, p)
#else
layout(set = 0, binding = 0) uniform sampler2D lumaTex;
#define lumaAt(p) textureLod(lumaTex, p, 0.0).r
#endif
#endif

// BarsProbe's Push.
layout(push_constant) uniform Push {
  vec4 yuvRange;  // the frame's YuvColor::neutralRange
  vec4 area;      // the strip's taps: x, y, width, height in texture coordinates
  vec2 seed;      // this probe's R2 offset (barsSeed)
} u;

layout(location = 0) out vec4 fragColor;

void main() {
  // As barsTap: tap i of the strip.
  float i = floor(gl_FragCoord.x);
  vec2 at = u.area.xy + fract(u.seed + i * vec2(0.7548776662466927, 0.5698402909980532)) * u.area.zw;
  fragColor = vec4(clamp(lumaAt(at) * u.yuvRange.x + u.yuvRange.y, 0.0, 1.0));
}
