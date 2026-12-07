#version 450

// HdrPeak's second pass (hdr_peak.h): each of its 32 x 18 pixels takes a
// block of hdr_peak.frag's pixels and gives their brightest light and the
// sum of their logs, so the CPU reads 576 pairs.

layout(set = 0, binding = 0) uniform sampler2D grid;

layout(location = 0) out vec2 result;

void main() {
  ivec2 block = textureSize(grid, 0) / ivec2(32, 18);
  ivec2 first = ivec2(gl_FragCoord.xy) * block;
  float peak = 0.0, logs = 0.0;
  for (int j = 0; j < block.y; ++j)
    for (int i = 0; i < block.x; ++i) {
      vec2 v = texelFetch(grid, first + ivec2(i, j), 0).rg;
      peak = max(peak, v.r);
      logs += v.g;
    }
  result = vec2(peak, logs);
}
