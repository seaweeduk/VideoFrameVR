#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#ifdef TP10
#extension GL_EXT_nonuniform_qualifier : require
#endif

// The first half-size level of a decoded frame. Average the four texels'
// linear colours, not their signals: a single bright PQ texel must
// contribute a quarter of its mapped light. The sRGB attachment does the
// encoding.

#include "video.glsl"

layout(push_constant) uniform Push {
  vec4 yuv;
  vec4 yuvMatrix;
  uint flags;
  float kneeSignal;
  float peakSignal;
  float peakLight;
} u;

uint drawFlags() { return u.flags; }

layout(location = 0) out vec4 fragColor;

#ifdef TP10
#define lumaTex tp10Bands[0]
#else
layout(set = 0, binding = 0) uniform sampler2D lumaTex;
#endif

// A block whose four texels' signals are this close converts their mean:
// within an 8-bit step of converting each (half a step without HDR). Film
// grain stays under it, an edge does not.
const float kFlat = 0.03;

#ifndef YCBCR
layout(set = 0, binding = 1) uniform sampler2D chromaTex;

// One gather for the four luma samples. centre is in source texels, halfway
// between the rows and columns of the block.
vec4 lumaBlock(vec2 centre, vec2 size) {
#ifdef TP10
  // Unlike tp10Luma, take the first band that covers this pair of rows.
  // Bands end on even rows, so a pair never straddles the boundary.
  float full = float(textureSize(lumaTex, 0).y);
  float x = centre.x / size.x;
  if (centre.y < full) return textureGather(lumaTex, vec2(x, centre.y / full));
  float step = floor(full / 128.0) * 64.0;
  float band = 1.0 + floor((centre.y - full) / step);
  float row0 = band * step;
  float y = (centre.y - row0) / min(full, size.y - row0);
  return textureGather(tp10Bands[nonuniformEXT(int(band))], vec2(x, y));
#else
  return textureGather(lumaTex, centre / size);
#endif
}

// Each texel's chroma: its own weights of the chroma samples around it,
// even in 4:2:0.
void blockChroma(vec2 centre, vec2 size, out vec2 tl, out vec2 tr, out vec2 bl, out vec2 br) {
#if defined(TP10) || defined(HDR)
  // A filtered read of 10-bit chroma costs the Frame about three gathers.
  // Where chroma sits on a luma column the four texels weigh the same few
  // samples: a, b in this column and the next, c, d in the row below those.
  if (u.yuvMatrix.z != 0.0) {
    bool top = u.yuvMatrix.w != 0.0;
    vec2 corner = vec2(centre.x + 1.0, centre.y + (top ? 1.0 : -1.0)) / size;
    vec4 cb = textureGather(chromaTex, corner, 0), cr = textureGather(chromaTex, corner, 1);
    vec2 a = vec2(cb.w, cr.w), b = vec2(cb.z, cr.z), c = vec2(cb.x, cr.x), d = vec2(cb.y, cr.y);
    if (top) {
      // Chroma on the first of each two rows too (UHD video): a is the
      // block's own sample.
      tl = a;
      tr = (a + b) * 0.5;
      bl = (a + c) * 0.5;
      br = (tr + (c + d) * 0.5) * 0.5;
    } else {
      // Chroma between the two rows: c is the block's own sample, and
      // each row takes a quarter from the chroma row beyond it.
      corner.y += 2.0 / size.y;
      cb = textureGather(chromaTex, corner, 0);
      cr = textureGather(chromaTex, corner, 1);
      vec2 mid = (c + d) * 0.5, below = vec2(cb.x, cr.x);
      tl = mix(c, a, 0.25);
      tr = mix(mid, (a + b) * 0.5, 0.25);
      bl = mix(c, below, 0.25);
      br = mix(mid, (below + vec2(cb.y, cr.y)) * 0.5, 0.25);
    }
    return;
  }
#endif
  vec2 lo = (centre - 0.5) / size + u.yuvMatrix.zw, hi = (centre + 0.5) / size + u.yuvMatrix.zw;
  tl = textureLod(chromaTex, lo, 0.0).rg;
  tr = textureLod(chromaTex, vec2(hi.x, lo.y), 0.0).rg;
  bl = textureLod(chromaTex, vec2(lo.x, hi.y), 0.0).rg;
  br = textureLod(chromaTex, hi, 0.0).rg;
}
#endif

#ifdef HDR
// Rational fit to sqrt(pqToLinear(e)) on [0,1], in reference whites.
// Subtract the squared intercept so black stays black. This saves two
// powers per channel on every source texel, even below the knee.
vec3 mipLight(vec3 e) {
  vec3 a = (((0.420918103 * e + 0.180764193) * e + 1.40601564) * e + 0.545401299) * e +
           0.000995213558;
  vec3 b = (0.658467437 * e - 2.25989868) * e + 1.96533248;
  vec3 r = a / b;
  return max(r * r - 2.56426e-7, 0.0);
}

float brightest(vec3 c) { return max(max(c.r, c.g), c.b); }

// A texel's light after the slope, from its signals.
vec3 light(vec3 e) {
  return ((u.flags & kHlg) != 0u ? hlgToLinear(e) : mipLight(e)) * u.yuvMatrix.y;
}

// The tone curve for light c with signals e, where a channel reaches the knee.
vec3 curve(vec3 c, vec3 e) {
  vec2 tone = u.yuvMatrix.xy;
  if (brightest(c) < abs(tone.x)) return c;
  if (tone.x < 0.0) return hdrClip(c, -tone.x);

  // At unit slope e is already the PQ signal hdrKnee recovers from q.
  // In signal units BT.2390's cubic simplifies to s + (s-k)*t*(t/3-1).
  if ((u.flags & kHlg) != 0u || tone.y != 1.0) e = pqSignalOfQ(pow(c / kPqWhite, vec3(kPqM1)));
  vec3 s = min(e, u.peakSignal);
  vec3 d = max(s - u.kneeSignal, 0.0);
  vec3 t = d / max(u.peakSignal - u.kneeSignal, 1e-6);
  vec3 mapped = mipLight(s + d * t * (t * (1.0 / 3.0) - 1.0));
  float high = brightest(mapped), before = min(brightest(c), u.peakLight);
  float blend = 0.9 * pow(max(high - 0.18, 1e-6), 0.2);
  return mix(c * (high / before), mapped, blend);
}

vec3 toLinear(vec3 e) { return hdrGamut(curve(light(e), e)); }
#else
vec3 toLinear(vec3 e) {
  return (u.flags & kTvGamma) != 0u ? pow(e, vec3(2.4)) : srgbToLinear(e);
}
#endif

YUV_P vec3 signals(float y, vec2 c) {
  return clamp(yuvToRgb(y, c, u.yuv, videoKrKb(u.yuvMatrix)), 0.0, 1.0);
}

// Four texels' colour, from their lumas and each one's chroma.
vec3 blockColor(vec4 y, vec2 c0, vec2 c1, vec2 c2, vec2 c3) {
  // The most their signals can differ by: luma's range, and chroma's as it
  // reaches red or blue (green's share of both is always less).
  YUV_P vec2 k = videoKrKb(u.yuvMatrix);
  YUV_P vec2 dc = (max(max(c0, c1), max(c2, c3)) - min(min(c0, c1), min(c2, c3))) * (2.0 * u.yuv.z) *
                  (1.0 - k.yx);
  YUV_P float dy = (max(max(y.x, y.y), max(y.z, y.w)) - min(min(y.x, y.y), min(y.z, y.w))) * u.yuv.x;
  bool even = dy + max(dc.x, dc.y) < kFlat;
#ifdef HDR
  // ... but not under a curve without a knee: some of the four may be past
  // the light it clips at.
  even = even && u.yuvMatrix.x >= 0.0;
#endif
  if (even) return toLinear(signals(dot(y, vec4(0.25)), (c0 + c1 + c2 + c3) * 0.25));
  // One texel at a time: the fewer values a fragment holds at once, the
  // more of them the Frame's GPU works on together.
  vec3 color = toLinear(signals(y.x, c0));
  color += toLinear(signals(y.y, c1));
  color += toLinear(signals(y.z, c2));
  color += toLinear(signals(y.w, c3));
  return color * 0.25;
}

void main() {
  vec2 size = videoSize(lumaTex, chromaTex);
  vec2 centre = gl_FragCoord.xy * 2.0;
#ifdef YCBCR
  // The Q08C sampler places chroma itself and has no gather: a read per
  // texel, each with its own chroma.
  vec2 lo = (centre - 0.5) / size, hi = (centre + 0.5) / size;
  vec3 s0 = textureLod(lumaTex, lo, 0.0).rgb, s1 = textureLod(lumaTex, vec2(hi.x, lo.y), 0.0).rgb;
  vec3 s2 = textureLod(lumaTex, vec2(lo.x, hi.y), 0.0).rgb, s3 = textureLod(lumaTex, hi, 0.0).rgb;
  vec3 color = blockColor(vec4(s0.g, s1.g, s2.g, s3.g), s0.br, s1.br, s2.br, s3.br);
#else
  // The chroma reads start before a luma band is chosen.
  vec2 tl, tr, bl, br;
  blockChroma(centre, size, tl, tr, bl, br);
  vec4 y = lumaBlock(centre, size);  // gather order: bl, br, tr, tl
  vec3 color = blockColor(y.wzxy, tl, tr, bl, br);
#endif
#ifdef HDR
  // Dither before the first 8-bit store, while dark gradients still
  // have the decoder's precision. The pattern stays fixed to the film.
  color = hdrDither(color, gl_FragCoord.xy);
#endif
  fragColor = vec4(color, 1.0);
}
