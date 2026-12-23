#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_control_flow_attributes : require

// DepthEstimator's patch (depth_estimator.cpp, kFragment) from a decoded
// frame mpv handed out, which stays out of GL (DirectDepth): the same
// lookups and results, from its two planes, (TP10) a Q10C frame's TP10
// descriptors, or (YCBCR) a Q08C frame's one image (video.glsl). (HDR) An
// HDR frame's picture as the eyes show it: BT.2020's matrix, its tone in
// yuvMatrix.xy (hdrToSdr).

#include "video.glsl"

uint drawFlags() { return 0u; }

#ifdef TP10
#define lumaAt(p) tp10Luma(chromaTex, p)
#define pictureSize() videoSize(tp10Bands[0], chromaTex)
#else
layout(set = 0, binding = 0) uniform sampler2D lumaTex;
#define pictureSize() vec2(textureSize(lumaTex, 0))
#endif
#ifdef YCBCR
// Both planes through the Y'CbCr sampler (video.glsl's videoTap): g = Y, b = Cb, r = Cr.
#define lumaAt(p) textureLod(lumaTex, p, 0.0).g
#define chromaAt(p) textureLod(lumaTex, p, 0.0).br
#else
layout(set = 0, binding = 1) uniform sampler2D chromaTex;
#ifndef TP10
#define lumaAt(p) textureLod(lumaTex, p, 0.0).r
#endif
#define chromaAt(p) textureLod(chromaTex, p + u.yuvMatrix.zw, 0.0).rg
#endif

// DirectDepth::Push.
layout(push_constant) uniform Push {
  vec4 rect;  // viewport x, y, width, height
  vec4 yuvRange;
  vec4 yuvMatrix;
  vec2 start;  // alpha, beta at the first pixel's corner
  vec2 eyeScale;
  vec2 eyeOffset;
  vec2 alphaCenter;
  vec2 alphaScale;  // without a packed mask: unused columns and rows (DepthPatch)
  float step;
  float fisheyeFov;
  int mode;        // 0: an eye's patch, 1: the whole eye scaled down, 2: MaskProbe's, 3: KeyPicker's,
                   // 4: 0 from the luma alone (DepthPatch::lumaOnly)
  int projection;  // 0 = 180, 2 = fisheye
  int flip;
  int alphaPacked;  // as DepthPatch's
  float greenKey;
#ifdef HDR
  int hlg;  // HLG signals, not PQ
#else
  int tvGamma;  // the frame's (kTvGamma)
#endif
  float keyColour;  // as DepthPatch's
  float keyCut;
} u;

layout(location = 0) out vec4 fragColor;

const int kMaxTaps = 8;
#ifdef FOCUS
// Q08C autofocus without a mask or key, including its scene-cut thumbnail.
const bool kFocus = true;
#else
const bool kFocus = false;
#endif

vec3 yuvTexel(vec2 p) {
  float y = lumaAt(p) * u.yuvRange.x + u.yuvRange.y;
  vec2 c = chromaAt(p) * u.yuvRange.z + u.yuvRange.w;
#ifdef HDR
  float kr = 0.2627, kb = 0.0593, kg = 1.0 - kr - kb;
#else
  float kr = u.yuvMatrix.x, kb = u.yuvMatrix.y, kg = 1.0 - kr - kb;
#endif
  vec3 e = clamp(vec3(y + 2.0 * (1.0 - kr) * c.y,
                      y - (2.0 * kb * (1.0 - kb) * c.x + 2.0 * kr * (1.0 - kr) * c.y) / kg,
                      y + 2.0 * (1.0 - kb) * c.x), 0.0, 1.0);
#ifdef HDR
  return hdrToSdr(e, u.yuvMatrix.xy, u.hlg != 0);
#else
  return mix(e / 12.92, pow((e + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), e));
#endif
}

// Y' alone, in linear light: the scene-cut thumbnail (mode 1) keeps only
// luminance, so it skips the chroma lookups and the conversion.
float lumaTexel(vec2 p) {
  float y = clamp(lumaAt(p) * u.yuvRange.x + u.yuvRange.y, 0.0, 1.0);
#ifdef HDR
  return hdrToSdr(vec3(y), u.yuvMatrix.xy, u.hlg != 0).g;
#else
  return y < 0.04045 ? y / 12.92 : pow((y + 0.055) / 1.055, 2.4);
#endif
}

vec3 picture(vec2 p, vec2 dx, vec2 dy, bool lumaOnly) {
  vec2 size = pictureSize();
  int nx = clamp(int(ceil(length(dx * size))), 1, kMaxTaps);
  int ny = clamp(int(ceil(length(dy * size))), 1, kMaxTaps);
#if defined(YCBCR) || defined(THUMBNAIL)
  // A large Q08C or SDR TP10 picture reaches the tap limit in the scene-cut
  // thumbnail. In the focus build half a row at a time is faster than a
  // whole row. Keep the same taps and sum order.
  if (lumaOnly && nx == kMaxTaps && ny == kMaxTaps) {
    float l = 0.0;
#ifdef FOCUS
    const int batch = kMaxTaps / 2;
    [[dont_unroll]] for (int start = 0; start < kMaxTaps * kMaxTaps; start += batch)
      [[unroll]] for (int k = 0; k < batch; ++k) {
        int i = (start + k) % kMaxTaps, j = (start + k) / kMaxTaps;
#else
    [[dont_unroll]] for (int j = 0; j < kMaxTaps; ++j)
      [[unroll]] for (int i = 0; i < kMaxTaps; ++i) {
#endif
        vec2 q = p + ((float(i) + 0.5) / float(kMaxTaps) - 0.5) * dx +
                 ((float(j) + 0.5) / float(kMaxTaps) - 0.5) * dy;
        l += lumaTexel(q);
      }
    return vec3(l / float(kMaxTaps * kMaxTaps));
  }
#endif
  vec3 sum = vec3(0.0);
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) {
      vec2 q = p + ((float(i) + 0.5) / float(nx) - 0.5) * dx + ((float(j) + 0.5) / float(ny) - 0.5) * dy;
      sum += lumaOnly ? vec3(lumaTexel(q)) : yuvTexel(q);
    }
  return sum / float(nx * ny);
}

// Display values e of the frame as the scene's colour key compares them
// (surround.frag): linearToSrgb() of what videoTap() makes of them.
#ifdef HDR
vec3 keyed(vec3 e) { return e; }
#else
vec3 keyed(vec3 e) { return u.tvGamma != 0 ? linearToSrgb(pow(e, vec3(2.4))) : e; }
#endif

// A texel's display values as the frame came (before TV gamma; an HDR
// frame's after its tone curve, as the key compares them).
vec3 frameTexel(vec2 p) {
#ifdef HDR
  vec3 e = clamp(yuvToRgb(lumaAt(p), chromaAt(p), u.yuvRange, vec2(0.2627, 0.0593)), 0.0, 1.0);
  return linearToSrgb(hdrToSdr(e, u.yuvMatrix.xy, u.hlg != 0));
#else
  return clamp(yuvToRgb(lumaAt(p), chromaAt(p), u.yuvRange, u.yuvMatrix.xy), 0.0, 1.0);
#endif
}

void main() {
  vec2 p = gl_FragCoord.xy - u.rect.xy;
  if (!kFocus && u.mode == 3) {
    // KeyPicker (DepthPatch::keyPick): at x 0..2 channel x of the mean of
    // the 5 x 5 texels around start, kept within the eye's part (eyeOffset,
    // eyeScale), as the frame came, at 3 their spread as the key compares
    // them.
    vec2 size = pictureSize();
    vec2 lo = u.eyeOffset * size + 0.5, hi = (u.eyeOffset + u.eyeScale) * size - 0.5;
    vec2 centre = floor(u.start * size) + 0.5;
    vec3 sum = vec3(0.0), least = vec3(1.0), most = vec3(0.0);
    for (int j = -2; j <= 2; ++j)
      for (int i = -2; i <= 2; ++i) {
        vec3 e = frameTexel(clamp(centre + vec2(i, j), lo, hi) / size), t = keyed(e);
        sum += e;
        least = min(least, t);
        most = max(most, t);
      }
    vec3 mean = sum / 25.0, spread = most - least;
    fragColor = vec4(p.x < 1.0   ? mean.r
                     : p.x < 2.0 ? mean.g
                     : p.x < 3.0 ? mean.b
                                 : max(max(spread.r, spread.g), spread.b));
    return;
  }
  if (!kFocus && u.mode == 2) {
    // MaskProbe (DepthPatch::maskProbe): VideoCheck's blue, at least 0.6 in
    // display values with red and green at most 0.2, in linear values.
    vec2 m = p / u.rect.zw - 0.5;
    vec3 c = yuvTexel(fract(u.alphaCenter + m * u.alphaScale));
    fragColor = vec4(length(m) > 0.5                                 ? -1.0
                     : c.b >= 0.318 && c.r <= 0.0331 && c.g <= 0.0331 ? 1.0
                                                                       : 0.0);
    return;
  }
  vec2 uv;
  bool inside = true;
  if (u.mode == 1) {
    uv = vec2(p.x / u.rect.z, 1.0 - p.y / u.rect.w);
  } else {
    float alpha = u.start.x + p.x * u.step, beta = u.start.y + p.y * u.step;
    vec3 dir = vec3(cos(alpha), sin(alpha) * sin(beta), -sin(alpha) * cos(beta));
    if (u.projection == 2) {
      float theta = acos(clamp(-dir.z, -1.0, 1.0));
      float r = theta / u.fisheyeFov;
      vec2 d = dir.xy;
      float len = length(d);
      d = len > 1e-6 ? d / len : vec2(0.0);
      uv = vec2(0.5 + r * d.x, 0.5 - r * d.y);
      inside = r <= 0.49;
    } else {
      float lon = atan(dir.x, -dir.z);
      float lat = asin(clamp(dir.y, -1.0, 1.0));
      uv = vec2(0.5 + lon / PI, 0.5 - lat / PI);
      inside = abs(lon) <= 0.49 * PI;
    }
  }
  if (u.flip != 0) uv.y = 1.0 - uv.y;
  vec2 dx = dFdx(uv), dy = dFdy(uv);
  // Keep the derivatives at the edge of each search. The two searches
  // extend in opposite directions; only the right one tries row offsets.
  if (u.mode == 0 && u.alphaPacked == 0) {
    vec2 trim = u.alphaScale;
    bool left = u.eyeOffset == vec2(0.0);
    if (left ? p.x >= u.rect.z - trim.x || min(p.y, u.rect.w - p.y) < trim.y
             : p.x < trim.x) {
      fragColor = vec4(0.0);
      return;
    }
  }
  if (u.mode == 4) {
    // The unmasked menu match only needs local brightness contrast. Read
    // the decoder's luma plane at four points within the sample footprint.
    vec2 at = u.eyeOffset + clamp(uv, 0.0005, 0.9995) * u.eyeScale;
    vec2 a = (dx + dy) * u.eyeScale * 0.25, b = (dx - dy) * u.eyeScale * 0.25;
    float y = 0.25 * (lumaAt(at + a) + lumaAt(at - a) + lumaAt(at + b) + lumaAt(at - b));
    fragColor = vec4(inside ? clamp(y * u.yuvRange.x + u.yuvRange.y, 0.0, 1.0) : -1.0);
    return;
  }
  vec3 c = picture(u.eyeOffset + clamp(uv, 0.0005, 0.9995) * u.eyeScale, dx * u.eyeScale,
                   dy * u.eyeScale, u.mode == 1);
  float l = pow(max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0), 1.0 / 2.2);
  if (kFocus) {
    fragColor = vec4(inside ? l : -1.0);
    return;
  }
  bool clear = false;
  if (u.mode == 0 && u.alphaPacked != 0) {
    vec2 m = uv - 0.5;
    vec3 mask = picture(fract(u.alphaCenter + m * u.alphaScale), dx * u.alphaScale,
                        dy * u.alphaScale, false);
    // Red below 0.5 in display values; or its colours, as the scene adds them up.
    if (u.alphaPacked == 1) {
      clear = mask.r < 0.214;
    } else {
      vec3 v = clamp(mask, 0.0, 1.0);  // to display values, as the scene reads them
      vec3 e = mix(12.92 * v, 1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, v));
      clear = e.r + e.b + min(e.r, e.b) < 0.5;
    }
  } else if (u.mode == 0 && u.greenKey > 0.0) {
    vec3 e = pow(max(c, 0.0), vec3(1.0 / 2.2));
    clear = (e.g - max(e.r, e.b)) / max(e.g, 0.04) > u.greenKey;
  } else if (u.mode == 0 && u.keyCut > 0.0) {
    // A flat background's key, in display values as the scene compares them.
    vec3 e = keyed(linearToSrgb(clamp(c, 0.0, 1.0)));
    clear = distance(keySpace(e), keySpace(keyColour(u.keyColour))) <= u.keyCut;
  }
  fragColor = vec4(!inside ? -1.0 : clear ? -0.5 : l);
}
