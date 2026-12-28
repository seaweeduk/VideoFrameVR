#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#ifdef TP10
#extension GL_EXT_nonuniform_qualifier : require
layout(constant_id = 3) const bool kSingleBand = false;
#define TP10_SCREEN
#endif

#include "screen.glsl"

#ifdef TP10
#define tex tp10Bands[0]  // a Q10C frame's luma (video.glsl), always kYuv
#else
layout(set = 0, binding = 0) uniform sampler2D tex;
#endif
layout(set = 0, binding = 1) uniform sampler2D chromaTex;  // kYuv
#ifdef DIRECT_MIP
layout(set = 1, binding = 0) uniform sampler2D reduced;
#endif
layout(constant_id = 0) const int kScreenPass = 0;
const int kRoomCapture = 1, kMounted = 2, kMountedNoBars = 3;  // the last: without letterbox()
// What tex holds (video.glsl's kSource...); -1: an image or planes, from the
// draw. A Y'CbCr image (2) is sampled from its only level.
layout(constant_id = 1) const int kSource = -1;
// Direct decoder frames, one tap with picture adjustments already in the
// conversion. Keep the footprint loops out of these pipelines.
layout(constant_id = 2) const bool kSingleTap = false;
int source() {
  if (kSource >= 0) return kSource;
  return (pc.draw.mode.y & kYuv) != 0u ? kSourcePlanes : kSourceImage;
}

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 fragColor;

// A regular grid can hit only the dark or only the light stripes of a
// moving pattern. Give each 2 x 2 block a fixed random offset (lowbias32,
// as in sky.frag). Stagger neighbouring rows and columns by half a cell
// so the four taps together cover all four quarters of a sample cell.
vec2 roomOffset() {
  uvec2 cell = uvec2(gl_FragCoord.xy);
  uvec2 block = cell >> 1;
  uint n = block.x * 0x9e3779b9u + block.y * 0x85ebca6bu + 7919u;
  n = (n ^ (n >> 16)) * 0x7feb352du;
  n = (n ^ (n >> 15)) * 0x846ca68bu;
  n ^= n >> 16;
  uvec2 pair = uvec2(n & 65535u, n >> 16) ^ ((cell.yx & 1u) << 15);
  return (vec2(pair) + 0.5) / 65536.0 - 0.5;
}

// The picture at uv (0..1 in this eye's part), kept m inside it, sampled
// with the gradients dx, dy: through the mipmaps, or without them over the
// pixel's footprint.
vec3 picture(vec2 uv, vec2 m, vec2 dx, vec2 dy, EyeData e, uint flags) {
#ifdef DIRECT_MIP
  // The decoder owns level zero. The other levels start at half size,
  // so textureGrad selects the right pair without a bias. Only the first
  // octave needs a blend across the two images. Use the shorter axis for
  // that transition so the screen keeps its detail at an angle.
  vec2 p = e.stereo.zw + clamp(uv, m, 1.0 - m) * e.stereo.xy;
  vec2 x = dx * e.stereo.xy, y = dy * e.stereo.xy;
  vec2 size = videoSize(tex, chromaTex);
  vec2 a = x * size, b = y * size;
  float span2 = min(dot(a, a), dot(b, b));
  if (span2 >= 4.0) return textureGrad(reduced, p, x, y).rgb;
  vec3 full = videoTap(tex, chromaTex, p, source(), pc.draw.yuv, pc.draw.yuvMatrix);
  if (span2 <= 1.0) return full;
  return mix(full, textureGrad(reduced, p, x, y).rgb, 0.5 * log2(span2));
#else
  if (kSource == kSourceYcbcr || baseLevel(flags))
    return footprintSample(tex, chromaTex, source(), pc.draw.yuv, pc.draw.yuvMatrix, uv, dx, dy,
                           e.stereo, m, 1.0 - m, int(pc.draw.mode.z));
  vec2 eyeUv = e.stereo.zw + clamp(uv, m, 1.0 - m) * e.stereo.xy;
  return textureGrad(tex, eyeUv, dx * e.stereo.xy, dy * e.stereo.xy).rgb;
#endif
}

vec3 baseTap(vec2 uv, vec2 m, vec4 stereo) {
  vec2 p = stereo.zw + clamp(uv, m, 1.0 - m) * stereo.xy;
  return videoTap(tex, chromaTex, p, source(), pc.draw.yuv, pc.draw.yuvMatrix);
}

// The edge of an encoded black bar is *inside* the picture. A single
// sample can jump across it even at full shading rate. The room capture
// tells us roughly where to look; only filter a dark-to-light transition
// in the current eye's actual frame. Never draw an edge at the estimate.
vec3 letterbox(vec3 centre, vec2 m, vec2 dx, vec2 dy, vec4 stereo) {
  float row = min(vUV.y, 1.0 - vUV.y) * float(pc.draw.mode.w);
  if (abs(row - (float(pc.draw.mode.x) + 0.5)) > 1.25) return centre;
  float span = length(vec2(dx.y, dy.y));
  float minified = smoothstep(2.0 * m.y, 4.0 * m.y, span);
  if (minified == 0.0) return centre;
  // Test just beyond the filter, allowing for bilinear interpolation.
  // Otherwise the filter switches off as its last tap crosses the edge.
  vec2 guard = vec2(0.0, (vUV.y < 0.5 ? 1.0 : -1.0) * (0.75 * span + 2.0 * m.y));
  vec3 outer = baseTap(vUV - guard, m, stereo);
  vec3 inner = baseTap(vUV + guard, m, stereo);
  float dark = max(outer.r, max(outer.g, outer.b));
  float bright = max(inner.r, max(inner.g, inner.b));
  float weight = (1.0 - smoothstep(0.002, 0.014, dark)) * smoothstep(0.0005, 0.006, bright - dark);
  if (weight == 0.0) return centre;
  // Six intervals per fragment. The shoulders overlap the next fragment's
  // with complementary weights, keeping total coverage steady in motion.
  vec3 sum = centre;
  for (int i = 1; i <= 4; ++i) {
    vec2 stepUV = vec2(0.0, span * (float(i) / 6.0));
    vec3 pair = baseTap(vUV - stepUV, m, stereo) + baseTap(vUV + stepUV, m, stereo);
    sum += pair * min(1.0, 1.5 - float(i) / 3.0);
  }
  return mix(centre, sum / 6.0, weight * minified);
}

void main() {
  EyeData e = currentEye();
  uint flags = pc.draw.mode.y;
  // Half a texel inside this eye's part, so the other eye never bleeds in.
  vec2 m = 0.5 / (videoSize(tex, chromaTex) * e.stereo.xy);
  vec2 dx = dFdx(vUV), dy = dFdy(vUV);
  vec2 uv = vUV;
  if (kScreenPass == kRoomCapture) {
    vec2 offset = roomOffset();
    uv += dx * offset.x + dy * offset.y;
  }
  vec3 c = kSingleTap ? baseTap(uv, m, e.stereo) : picture(uv, m, dx, dy, e, flags);
#ifndef DIRECT_MIP
  if (kScreenPass == kMounted && pc.draw.mode.x != 0u &&
      (kSingleTap || (pc.draw.mode.z == 1u && (kSource == kSourceYcbcr || baseLevel(flags)))))
    c = letterbox(c, m, dx, dy, e.stereo);
#endif
  if (!kSingleTap) c = adjustPicture(c, pc.draw.adjust.xyz);
  c = applyLook(c, e, flags, gl_FragCoord.xy);
#ifdef SHARPEN
  // Only in the pipeline for it, as in surround.frag.
  float strength = pc.draw.adjust.w;
#else
  const float strength = 0.0;
#endif
  if (strength > 0.0) {
    // The picture one eye pixel to each side, as those pixels sample it
    // (it stops at the picture's edges).
    vec2 steps[4] = vec2[](-dFdxFine(vUV), dFdxFine(vUV), -dFdyFine(vUV), dFdyFine(vUV));
    vec2 pixels[4] = vec2[](vec2(-1.0, 0.0), vec2(1.0, 0.0), vec2(0.0, -1.0), vec2(0.0, 1.0));
    vec3 n[4];
    for (int i = 0; i < 4; ++i) {
      n[i] = applyLook(adjustPicture(picture(vUV + steps[i], m, dx, dy, e, flags),
                                     pc.draw.adjust.xyz),
                       e, flags, gl_FragCoord.xy + pixels[i]);
      n[i] = clamp(n[i], 0.0, 1.0);
    }
    c = sharpen(clamp(c, 0.0, 1.0), n[0], n[1], n[2], n[3], strength);
  }
  c += c * pc.draw.color.rgb;  // the colour balance
#ifdef HDR
  c = hdrDither(c, gl_FragCoord.xy);
#endif
  // Fade the outline inward: how far inside each edge, in fragments.
  // Worked out here, after the picture's reads: before them it measured
  // about 2% more GPU time per drawn frame on the Frame.
  vec2 distance = min(vUV, 1.0 - vUV) / (abs(dx) + abs(dy));
  vec2 inside = clamp(distance, 0.0, 1.0);
  if (kScreenPass >= kMounted && (flags & kPhoto) == 0u) {
    // A fragment-wide box filtered by a half-fragment box. Ease the
    // transition against black while preserving coverage across pixels.
    vec2 d = clamp(distance, 0.0, 1.5);
    vec2 lo = max(0.5 - d, 0.0), hi = max(d - 1.0, 0.0);
    inside = d - 0.25 + lo * lo - hi * hi;
  }
  // Premultiplied by the opacity and that cover.
  fragColor = vec4(clamp(c, 0.0, 1.0), 1.0) * (pc.draw.color.a * inside.x * inside.y);
}
