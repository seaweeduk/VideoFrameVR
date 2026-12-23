#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// HdrPeak's second pass (hdr_peak.h): each of its 32 x 18 pixels takes a
// block of hdr_peak.frag's pixels and gives their brightest light and the
// sum of their logs, so the CPU reads 576 pairs. The block's size is a
// constant (HdrPeak's kBlock) and its pixels are gathered four at a time: a
// loop over a size read from the texture, with a fetch for each pixel, took
// the Steam Frame three times as long.

layout(set = 0, binding = 0) uniform sampler2D grid;

layout(location = 0) out vec2 result;

const int kBlock = 18;

void main() {
  vec2 texel = 1.0 / vec2(textureSize(grid, 0));
  // Where four pixels meet: the first four's of this block.
  vec2 first = floor(gl_FragCoord.xy) * float(kBlock) + 1.0;
  float peak = 0.0, logs = 0.0;
  for (int j = 0; j < kBlock / 2; ++j)
    for (int i = 0; i < kBlock / 2; ++i) {
      vec2 p = (first + vec2(2 * i, 2 * j)) * texel;
      vec4 light = textureGather(grid, p, 0), logLight = textureGather(grid, p, 1);
      peak = max(peak, max(max(light.x, light.y), max(light.z, light.w)));
      logs += (logLight.x + logLight.y) + (logLight.z + logLight.w);
    }
  result = vec2(peak, logs);
}
