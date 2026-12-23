// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// PQ (SMPTE ST 2084) and HLG (ARIB STD-B67) video, BT.2020, as mpv's vo_gpu
// shows it on an SDR display (video_shaders.c, pass_color_map with
// tone-mapping=bt.2390): display light in units of its 203 cd/m² reference
// white (HLG's through its OOTF), the BT.2390 curve
// per channel in PQ space relative to the peak, then blended towards
// scaling by the brightest channel's, BT.2020 to BT.709 with out-of-gamut
// colours desaturated towards luma. video.glsl's HDR builds; the knee and
// slope are HdrPeak's (HdrTone, hdr_peak.h).

const float kPqM1 = 2610.0 / 16384.0, kPqM2 = 2523.0 / 4096.0 * 128.0;
const float kPqC1 = 3424.0 / 4096.0, kPqC2 = 2413.0 / 4096.0 * 32.0, kPqC3 = 2392.0 / 4096.0 * 32.0;
const float kPqWhite = 10000.0 / 203.0;  // PQ's 10,000 cd/m² in reference whites
const float kPqWhiteSignal = 0.58068888;  // the PQ signal of reference white

// PQ signals to linear light (reference whites).
vec4 pqToLinear(vec4 e) {
  vec4 p = pow(e, vec4(1.0 / kPqM2));
  return pow(max(p - kPqC1, 0.0) / (kPqC2 - kPqC3 * p), vec4(1.0 / kPqM1)) * kPqWhite;
}
float pqToLinear(float e) {
  float p = pow(e, 1.0 / kPqM2);
  return pow(max(p - kPqC1, 0.0) / (kPqC2 - kPqC3 * p), 1.0 / kPqM1) * kPqWhite;
}
// The same, with q = (light / PQ's 10,000 cd/m²)^m1 on the way, which the
// signal of a multiple of the light starts from.
vec3 pqToLinear(vec3 e, out vec3 q) {
  vec3 p = pow(e, vec3(1.0 / kPqM2));
  q = max(p - kPqC1, 0.0) / (kPqC2 - kPqC3 * p);
  return pow(q, vec3(1.0 / kPqM1)) * kPqWhite;
}
// HLG signals to display light (reference whites), as mpv decodes them
// (pass_linearize, pass_ootf): the inverse OETF, with 75 % signal at
// reference white, then BT.2100's OOTF on BT.2020's luma for the 1,000 cd/m²
// display mpv assumes without metadata (system gamma 1.2).
const float kHlgA = 0.17883277, kHlgB = 0.28466892, kHlgC = 0.55991073;
const float kHlgWhite = 3.17955;  // the inverse OETF at 75 % signal
vec3 hlgToLinear(vec3 e) {
  e = clamp(e, 0.0, 1.0);
  vec3 s = mix(4.0 * e * e, exp((e - kHlgC) / kHlgA) + kHlgB, greaterThan(e, vec3(0.5)));
  s /= kHlgWhite;
  float y = max(dot(vec3(0.2627002, 0.6779981, 0.0593017), s), 1e-6);
  return s * ((1000.0 / 203.0) / pow(12.0 / kHlgWhite, 1.2) * pow(y, 0.2));
}

// Light's PQ signal, from its q.
vec3 pqSignalOfQ(vec3 q) { return pow((kPqC1 + kPqC2 * q) / (1.0 + kPqC3 * q), vec3(kPqM2)); }
float pqSignal(float l) {
  float q = pow(l / kPqWhite, kPqM1);
  return pow((kPqC1 + kPqC2 * q) / (1.0 + kPqC3 * q), kPqM2);
}

// The curve without a knee (the peak after the slope at most reference
// white): l (after the slope) clipped at the peak, and the blend at the peak.
vec3 hdrClip(vec3 l, float peak) {
  return mix(l, min(l, peak), 0.9 * pow(max(peak - 0.18, 1e-6), 0.2));
}

// The curve where a channel reaches its knee. l: linear light, q: its
// pqToLinear q; tone: HdrTone. The peak's signal (after the slope) comes from
// the knee's, which starts at 1.5 x white's signal - 0.5 x the peak's.
vec3 hdrKnee(vec3 l, vec3 q, vec2 tone) {
  float peakSignal = 3.0 * kPqWhiteSignal - 2.0 * pqSignal(tone.x);
  // The slope applies in linear light: q of slope x l is slope^m1 x l's.
  vec3 s = min(pqSignalOfQ(q * pow(tone.y, kPqM1)), peakSignal) / peakSignal;
  float maxLum = kPqWhiteSignal / peakSignal, ks = 1.5 * maxLum - 0.5;
  vec3 t = (s - ks) / (1.0 - ks), t2 = t * t, t3 = t2 * t;
  vec3 knee = (2.0 * t3 - 3.0 * t2 + 1.0) * ks + (t3 - 2.0 * t2 + t) * (1.0 - ks) +
              (-2.0 * t3 + 3.0 * t2) * maxLum;
  // The curve keeps the channels' order, so the brightest channel's value
  // is the largest of each.
  float before = max(max(s.r, s.g), s.b);
  vec4 mapped = pqToLinear(vec4(mix(knee, s, lessThan(s, vec3(ks))), before) * peakSignal);
  float peak = max(max(mapped.r, mapped.g), mapped.b);
  float blend = 0.9 * pow(max(peak - 0.18, 1e-6), 0.2);
  return mix(l * (peak * tone.y / max(mapped.a, 1e-6)), mapped.rgb, blend);
}

// Tone-mapped BT.2020 to linear BT.709, desaturating out-of-gamut colours.
vec3 hdrGamut(vec3 c) {
  c = mat3(1.660491, -0.1245505, -0.0181508, -0.5876411, 1.1328999, -0.1005789, -0.0728499,
           -0.0083494, 1.1187297) * c;
  float low = min(min(c.r, c.g), c.b);
  if (low < 0.0) {
    float luma = dot(c, vec3(0.212639, 0.7151687, 0.0721923));
    c = mix(c, vec3(luma), low / (low - luma));
  }
  float high = max(max(c.r, c.g), c.b);
  if (high > 1.0) c /= high;
  return clamp(c, 0.0, 1.0);
}

// e: PQ or (hlg) HLG signals (BT.2020); tone: HdrTone (the knee's light and
// the slope). Linear BT.709, 0..1.
vec3 hdrToSdr(vec3 e, vec2 tone, bool hlg) {
  // q: the light's in PQ (pqToLinear's), for the curve; HLG's only there.
  vec3 q, l = hlg ? hlgToLinear(e) : pqToLinear(e, q);
  // Below the knee in every channel the curve and its blend leave the light
  // as it is, after the slope.
  vec3 c = l * tone.y;
  if (max(max(c.r, c.g), c.b) >= abs(tone.x)) {
    if (hlg) q = pow(l / kPqWhite, vec3(kPqM1));
    c = tone.x < 0.0 ? hdrClip(c, -tone.x) : hdrKnee(l, q, tone);
  }
  return hdrGamut(c);
}

// mpv dithers the 8-bit image it draws (dither-depth=8), whose steps would
// band in the dark; the eye images are 8-bit too, so what the HDR builds
// write is dithered as well: a fixed pattern (interleaved gradient noise) of
// one sRGB step at the pixel, in linear light. c: linear, 0..1.
vec3 hdrDither(vec3 c, vec2 pixel) {
  float n = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))) - 0.5;
  // sRGB's step in linear light: its slope (2.4 / 1.055 x light^(1.4 / 2.4)),
  // or its linear toe's.
  vec3 step = max(2.2749 * pow(max(c, 0.0), vec3(0.583333)), vec3(1.0 / 12.92)) / 255.0;
  return c + n * step;
}
