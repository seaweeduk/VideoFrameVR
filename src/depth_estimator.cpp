// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "depth_estimator.h"

#include "stereo_correction.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {

// How the shaders read a packed mask (DepthPatch::alphaPacked).
int maskRule(const SeeThrough& s) {
  if (!s.packedAlpha) return 0;
  return s.maskColours == MaskColours::RedBlue ? 3 : 1;
}

// How near a flat background's colour the shaders' key leaves a pixel less
// than half there: clear in the patch (above 0).
float keyCut(const SeeThrough& s) { return s.keyCut + 0.5f * s.keySoft; }

constexpr float kDegree = 3.14159265f / 180.0f;
// Candidate depths: half-convergence angles (each camera's turn
// inward from parallel) from kAngleStart in steps of kAngleRange / accuracy,
// 64 × accuracy of them.
constexpr float kAngleStart = 0.0001f;
constexpr float kAngleRange = 0.008f;
// The patch's pixel pitch follows the candidates' disparity step (twice the
// angle step), kept between these; the match window is about 2.9° square.
constexpr float kMinStep = 0.04f * kDegree, kMaxStep = 0.16f * kDegree;
constexpr float kWindowAngle = 2.88f * kDegree;
constexpr int kMaxWindow = 72;
constexpr float kSearchMargin = 0.3f * kDegree;  // nearer than the nearest candidate
// Beyond the infinity of parallel cameras: videos shot with converged
// cameras have their backgrounds up to about 2.5° there.
constexpr float kFarMargin = 3.0f * kDegree;
constexpr int kMaxWidth = 2048;
// Real stereo video is not perfectly aligned vertically: its eyes often
// differ by up to about 1.6° (one camera pitched or rolled against the
// other), and matches are searched that far up and down until the video's
// offset is known from a few clear matches; then within a band around it
// (it varies by about that much across the picture).
constexpr float kVerticalSlack = 2.0f * kDegree;
constexpr float kVerticalBand = 0.5f * kDegree;
constexpr float kLearnCorrelation = 0.8f, kLearnMargin = 0.15f;
constexpr int kLearnSamples = 3;
constexpr double kLearnDecay = 0.95;      // per sample: about the last 20 count
constexpr double kMinRollSpread = 0.04;   // variance of u needed to fit a roll
constexpr double kMaxRoll = 3.0 * kDegree;
// The coarse pass's reduction, by the window's pixels: at the usual window
// its pixels are 0.16° to 0.32° apart (a quarter for pitches below 0.06°).
int coarseFactor(int window) { return window > 48 ? 4 : 2; }
// Rows above and below the window: the slack, and the refinement's.
int marginRows(float step, int window) {
  return static_cast<int>(std::ceil(kVerticalSlack / step)) + coarseFactor(window);
}
constexpr int kMaxMarginRows = static_cast<int>(2.0f / 0.04f) + 1 + 4;
// Passthrough (DepthRequest::reach): how far a see-through target's window
// may move to find video, and how much of each eye's moved window may still
// be clear (both together no more than the half the match allows).
constexpr float kMaxReach = 3.0f * kDegree;
constexpr int kMaxReachRows = static_cast<int>(3.0f / 0.04f) + 1;
constexpr float kReachClear = 0.25f;
constexpr int kMaxHeight = 2 * (kMaxWindow + 2 * kMaxMarginRows + 2 * kMaxReachRows) + 32;
static_assert(kMaxWidth <= DepthEstimator::kMaxPatchWidth && kMaxHeight <= DepthEstimator::kMenuRows,
              "DepthPatch images are smaller");
// A direction this close to the baseline sees (almost) no parallax.
constexpr float kMinSinAlpha = 0.34f;  // 20°

// Match quality limits (zero-mean normalized cross-correlation, -1..1, and
// the luminance spread of the patch, 0..1 perceptual).
constexpr float kMinCorrelation = 0.55f;
constexpr float kUniqueMargin = 0.08f;  // a second peak this close: ambiguous
// Below this spread, sampling noise decides the match. Plain walls, ceilings
// and dark rooms are a few times above it and match on their faint shading.
constexpr float kMinSpread = 0.0015f;
// The coarse pass's peaks within kRivalMargin of its best one are measured
// again at full resolution, at most kMaxPeaks of them.
constexpr float kRivalMargin = 0.15f;
constexpr int kMaxPeaks = 4;
// A disparity too large for either eye's window to be on the target itself
// (anchoredScore()'s kTooNear: nearer than about twice the nearest candidate)
// has only the two windows half of it away: it scores this much less.
constexpr float kUnanchored = 0.3f;
// Two peaks are the same depth, not rivals, within kSameAngle of disparity or
// kSameShare of it, or with no dip of kValley in the coarse curve between
// them (one broad peak).
constexpr float kSameAngle = 1.5f * kDegree, kSameShare = 0.2f, kValley = 0.08f;
// Farther than the infinity of parallel cameras by more than kBeyondFree, a
// match scores kBeyondCost less, until the video is known to reach that far
// (VerticalOffset::beyond).
constexpr float kBeyondFree = 0.5f * kDegree, kBeyondCost = 0.1f;
// An ambiguous match is still taken if it is farther than the held focus,
// scores kHeldCorrelation and the held depth fits worse by kHeldMargin
// (DepthRequest::held).
constexpr float kHeldCorrelation = 0.8f, kHeldMargin = 0.08f;
// A coarse score this far below the best one changes nothing, however much
// lower it really is: it is no peak to measure again, a dip between two
// peaks, and no fit for the held focus.
constexpr float kNoMatter = kRivalMargin + std::max(kValley, kHeldMargin);
// Patch values other than luminance: outside the picture, and (passthrough)
// showing the room, which is left out of the match.
constexpr float kOutside = -1.0f, kClear = -0.5f;

const char* kVertex = R"(#version 330 core
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
  gl_Position = vec4(p, 0.0, 1.0);
}
)";

// Mode 0: one eye's patch, pixel (i, j) at epipolar angles uStart + (i, j) *
// uStep (pixel centres), looked up with the video's projection. Mode 1: the
// whole eye scaled down. Writes perceptual luminance, or -1 outside the
// picture; -0.5 where passthrough shows the room (as SceneRenderer keys it,
// whatever is less than half opaque).
const char* kFragment = R"(#version 330 core
out vec4 fragColor;
uniform sampler2D uTex;
uniform int uMode;
uniform vec4 uRect;       // viewport x, y, width, height
uniform vec2 uStart;      // alpha, beta at the first pixel's corner
uniform float uStep;
uniform int uProjection;  // 0 = 180, 2 = fisheye (as the renderer)
uniform float uFisheyeFov;
uniform bool uFlip;
uniform vec2 uEyeScale;
uniform vec2 uEyeOffset;
// DeoVR's packed mask, read as surround.frag's kSeeThrough (1: red, 3: red
// and blue; 0 = none): centre and scale in the frame
uniform int uAlphaPacked;
uniform vec2 uAlphaCenter;
uniform vec2 uAlphaScale;
uniform float uGreenKey;    // > 0: a green screen, keyed above this greenness
uniform float uKeyCut;      // > 0: a flat background of the colour uKey, keyed within this
uniform vec3 uKey;          // (display values, as video.glsl's colourAlpha() compares them)
const float PI = 3.14159265359;
// The picture at p (frame coordinates) over the pixel's footprint dx, dy,
// through the mipmaps. Linear colour.
vec3 picture(vec2 p, vec2 dx, vec2 dy) {
  return textureGrad(uTex, p, dx, dy).rgb;
}
// Display values e as the colour key compares them (video.glsl).
vec3 keySpace(vec3 e) {
  return vec3(dot(e, vec3(0.299, 0.587, 0.114)) / 3.0, dot(e, vec3(-0.169, -0.331, 0.5)),
              dot(e, vec3(0.5, -0.419, -0.081)));
}
void main() {
  vec2 p = gl_FragCoord.xy - uRect.xy;
  vec2 uv;
  bool inside = true;
  if (uMode == 1) {
    uv = vec2(p.x / uRect.z, 1.0 - p.y / uRect.w);
  } else {
    float alpha = uStart.x + p.x * uStep, beta = uStart.y + p.y * uStep;
    vec3 dir = vec3(cos(alpha), sin(alpha) * sin(beta), -sin(alpha) * cos(beta));
    if (uProjection == 2) {
      float theta = acos(clamp(-dir.z, -1.0, 1.0));
      float r = theta / uFisheyeFov;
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
  if (uFlip) uv.y = 1.0 - uv.y;
  vec2 dx = dFdx(uv), dy = dFdy(uv);
  vec3 c = picture(uEyeOffset + clamp(uv, 0.0005, 0.9995) * uEyeScale, dx * uEyeScale,
                   dy * uEyeScale);
  float l = pow(max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0), 1.0 / 2.2);
  bool clear = false;
  if (uMode == 0 && uAlphaPacked != 0) {
    vec2 m = uv - 0.5;
    vec3 mask = picture(fract(uAlphaCenter + m * uAlphaScale), dx * uAlphaScale, dy * uAlphaScale);
    // Red below 0.5 in display values; or its colours, as the scene adds them up.
    if (uAlphaPacked == 1) {
      clear = mask.r < 0.214;
    } else {
      vec3 v = clamp(mask, 0.0, 1.0);  // to display values, as the scene reads them
      vec3 e = mix(12.92 * v, 1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, v));
      clear = e.r + e.b + min(e.r, e.b) < 0.5;
    }
  } else if (uMode == 0 && uGreenKey > 0.0) {
    vec3 e = pow(max(c, 0.0), vec3(1.0 / 2.2));
    clear = (e.g - max(e.r, e.b)) / max(e.g, 0.04) > uGreenKey;
  } else if (uMode == 0 && uKeyCut > 0.0) {
    vec3 v = clamp(c, 0.0, 1.0);  // to display values, as the scene reads them
    vec3 e = mix(12.92 * v, 1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, v));
    clear = distance(keySpace(e), keySpace(uKey)) <= uKeyCut;
  }
  fragColor = vec4(!inside ? -1.0 : clear ? -0.5 : l);
}
)";

// A view of one eye's patch inside the read-back pixels.
struct Image {
  const float* data;
  int stride, width, height;
  float at(int x, int y) const { return data[y * stride + x]; }
};

bool hasExcluded(const Image& im, int x0, int width, int y0, int height) {
  bool any = false;
  for (int y = 0; y < height; ++y) {
    const float* v = im.data + (y0 + y) * im.stride + x0;
    for (int x = 0; x < width; ++x) any |= !(v[x] >= 0);
  }
  return any;
}

// The part the coarse search reads, in reduced pixels (ends exclusive).
struct SearchArea {
  int x0, x1, y0, y1;
};

// The patch reduced F times (F×F averages of what is not clear; outside if
// any is, clear if all are). A row of the result at a time, each of its
// pixels adding up its F×F values in the same order as one on its own would,
// which lets the compiler work on several pixels with one instruction.
template <int F>
void shrinkBy(const Image& im, SearchArea a, std::vector<float>& out, std::vector<float>& sums,
              std::vector<int>& counts, std::vector<int>& outside) {
  const int w = im.width / F, h = im.height / F;
  out.resize(static_cast<size_t>(w) * h);
  // Usually every block has all F×F pixels. Average them directly without
  // keeping a count and an outside flag for each one.
  if (!hasExcluded(im, a.x0 * F, (a.x1 - a.x0) * F, a.y0 * F, (a.y1 - a.y0) * F)) {
    for (int y = a.y0; y < a.y1; ++y)
      for (int x = a.x0; x < a.x1; ++x) {
        float value = 0;
        for (int j = 0; j < F; ++j)
          for (int i = 0; i < F; ++i) value += im.at(F * x + i, F * y + j);
        out[y * w + x] = value / (F * F);
      }
    return;
  }
  sums.resize(w);
  counts.resize(w);
  outside.resize(w);
  float* sum = sums.data();
  int* count = counts.data();
  int* any = outside.data();
  for (int y = a.y0; y < a.y1; ++y) {
    std::fill(sums.begin(), sums.end(), 0.0f);
    std::fill(counts.begin(), counts.end(), 0);
    std::fill(outside.begin(), outside.end(), 0);
    for (int j = 0; j < F; ++j)
      for (int i = 0; i < F; ++i) {
        const float* v = im.data + (F * y + j) * im.stride + i;
        for (int x = a.x0; x < a.x1; ++x) {
          sum[x] += v[F * x] >= 0 ? v[F * x] : 0.0f;
          count[x] += v[F * x] >= 0;
          any[x] |= v[F * x] == kOutside;
        }
      }
    float* to = out.data() + static_cast<size_t>(y) * w;
    for (int x = a.x0; x < a.x1; ++x)
      to[x] = any[x] ? kOutside : count[x] ? sum[x] / count[x] : kClear;
  }
}

struct Correlation {
  bool valid = false;
  float score = -1;   // zero-mean normalized cross-correlation
  float spread = 0;   // the smaller of both windows' standard deviations
};

// Windows of size n×n with top-left corners (lx, ly) and (rx, ry); pixel
// pairs with a clear one are left out, and at least half must remain.
Correlation correlate(const Image& l, const Image& r, int lx, int ly, int rx, int ry, int n) {
  Correlation c;
  if (lx < 0 || rx < 0 || ly < 0 || ry < 0 || lx + n > l.width || rx + n > r.width ||
      ly + n > l.height || ry + n > r.height)
    return c;
  double sl = 0, sr = 0, sll = 0, srr = 0, slr = 0;
  int clear = 0;
  for (int y = 0; y < n; ++y) {
    const float* a = l.data + (ly + y) * l.stride + lx;
    const float* b = r.data + (ry + y) * r.stride + rx;
    for (int x = 0; x < n; ++x) {
      if (a[x] < 0 || b[x] < 0) {
        if (a[x] == kOutside || b[x] == kOutside) return c;
        ++clear;
        continue;
      }
      sl += a[x];
      sr += b[x];
      sll += a[x] * a[x];
      srr += b[x] * b[x];
      slr += a[x] * b[x];
    }
  }
  const double count = static_cast<double>(n) * n - clear;
  if (2 * clear > n * n) return c;
  const double vl = std::max(0.0, sll / count - (sl / count) * (sl / count));
  const double vr = std::max(0.0, srr / count - (sr / count) * (sr / count));
  c.valid = true;
  c.spread = static_cast<float>(std::sqrt(std::min(vl, vr)));
  const double denominator = std::sqrt(vl * vr);
  c.score = denominator > 1e-10
                ? static_cast<float>((slr / count - (sl / count) * (sr / count)) / denominator)
                : 0.0f;
  return c;
}

// Disparity d (pixels) splits around the patch centre (moved by sx): the
// left window moves left by half, the right one right by the rest.
int leftCorner(int width, int d, int n, int sx = 0) { return width / 2 - (d >> 1) - n / 2 + sx; }
int rightCorner(int width, int d, int n, int sx = 0) {
  return width / 2 + (d - (d >> 1)) - n / 2 + sx;
}

// How well disparity d holds with one eye's window on the target itself
// (corner x) and the other eye's a whole disparity away, for the better of
// both eyes (rows ly and ry). kTooNear: neither pair fits the patch, which
// ends where the nearest candidates' windows do. kNoAnchor: none to judge by
// (see-through, or off the picture). Only a lower score can change the
// match, so stop as soon as one anchor reaches the split windows' score.
constexpr float kTooNear = -2.0f, kNoAnchor = 2.0f;
float anchoredScore(const Image& l, const Image& r, int x, int ly, int ry, int d, int n,
                    float target) {
  float score = kTooNear;
  bool fits = false;
  for (int eye = 0; eye < (d == 0 ? 1 : 2); ++eye) {
    const int lx = eye ? x - d : x, rx = eye ? x : x + d;
    if (lx < 0 || rx < 0 || lx + n > l.width || rx + n > r.width) continue;
    fits = true;
    const Correlation c = correlate(l, r, lx, ly, rx, ry, n);
    if (c.valid) score = std::max(score, c.score);
    if (score >= target) break;
  }
  return score > kTooNear || !fits ? score : kNoAnchor;
}

// A pass of the match: every disparity dLow..dHigh at every row offset
// dyLow..dyHigh of the right window, as correlate() pairs them (the left
// window's top row is y0, both are moved across by sx).
struct Pass {
  int n, y0, sx, dLow, dHigh, dyLow, dyHigh;
};

// The matcher's buffers, kept from one measurement to the next (the worker's).
struct Scratch {
  std::vector<float> scores, fine, spreads;  // a pass's results, by disparity and row offset
  std::vector<int> summed, leftExcluded, rightExcluded;
  std::vector<double> leftMean, leftVariance, rightMean, rightVariance, products;
  std::vector<double> columns, columnSquares;  // slidingSums()' sums over a column of n pixels
  std::vector<float> leftRows, rightRows;  // the windows' rows laid out by disparity
  std::vector<float> left, right, rowSums;  // the patches reduced for the coarse pass
  std::vector<int> rowCounts, rowOutside;
  std::vector<float> curve;  // match()'s coarse score per disparity
  std::vector<int> order;    // and its disparities, best first
};

// f is coarseFactor()'s.
Image shrink(const Image& im, int f, SearchArea a, std::vector<float>& out, Scratch& s) {
  if (f == 4) shrinkBy<4>(im, a, out, s.rowSums, s.rowCounts, s.rowOutside);
  else shrinkBy<2>(im, a, out, s.rowSums, s.rowCounts, s.rowOutside);
  return {out.data(), im.width / f, im.width / f, im.height / f};
}

// How many windows' sums are added to for one pixel before the next one's
// turn: with only a few, each addition would wait for the last one to the
// same sum.
constexpr int kTogether = 256;

// How many pixels of each n×n window a match leaves out (clear ones), for the
// windows with top-left corners (x0 + k, y0 + j), k below `count` and j below
// `rows`, by summed counts. A pixel outside the picture counts as more than a
// whole window.
void excluded(const Image& im, int n, int x0, int count, int y0, int rows, std::vector<int>& sums,
              std::vector<int>& out) {
  const int width = count + n - 1, height = rows + n - 1, row = width + 1;
  out.assign(static_cast<size_t>(rows) * count, 0);
  // Most patches have nothing to leave out.
  if (!hasExcluded(im, x0, width, y0, height)) return;
  sums.assign(static_cast<size_t>(height + 1) * row, 0);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float v = im.at(x0 + x, y0 + y);
      const size_t i = static_cast<size_t>(y + 1) * row + x + 1;
      sums[i] = (v == kOutside ? n * n + 1 : v < 0) + sums[i - 1] + sums[i - row] -
                sums[i - row - 1];
    }
  for (int j = 0; j < rows; ++j)
    for (int k = 0; k < count; ++k)
      out[j * count + k] = sums[(j + n) * row + k + n] - sums[j * row + k + n] -
                           sums[(j + n) * row + k] + sums[j * row + k];
}

// Whether every sum of up to `terms` of the pixels x0 .. x0 + width - 1,
// y0 .. y0 + height - 1 of the image, or of their float squares, is exact in a
// double, and so the same in whatever order it is added up: addition and
// subtraction round only what a double cannot hold. With nonzero magnitudes in
// [2^lo, 2^(lo + spread)), between 2^-63 and 2^32 (where no square leaves the
// floats' normal range, and no value is infinite or NaN), their float squares
// are whole steps of 2^(2 lo - 23), up to 2^(2 lo + 2 spread). With b the bits
// `terms` needs, a sum of up to `terms` squares is at most
// 2^(b + 2 spread + 23) steps, and a double holds any whole number of steps up
// to 2^53: hence b + 2 spread <= 30. Plain sums need less. The exponents are
// read from the bits as integers, which the compiler compares several at a
// time.
bool sumsExact(const Image& im, int x0, int width, int y0, int height, int terms) {
  uint32_t most = 0, least = 0xffffffffu;
  for (int y = 0; y < height; ++y) {
    const float* v = im.data + (y0 + y) * im.stride + x0;
    for (int x = 0; x < width; ++x) {
      uint32_t u;
      std::memcpy(&u, v + x, sizeof(u));
      u &= 0x7fffffffu;
      most = std::max(most, u);
      least = std::min(least, u - 1);  // a zero wraps around, and so is never the least
    }
  }
  if (least == 0xffffffffu) return true;  // all zero
  const int maxE = static_cast<int>(most >> 23), minE = static_cast<int>((least + 1) >> 23);
  int bits = 0;
  while ((1 << bits) < terms) ++bits;
  return minE >= 64 && maxE <= 158 && bits + 2 * (maxE + 1 - minE) <= 30;
}

// The sums and sums of squares of those windows, into mean and variance, in
// the same order as correlate() adds them up (row by row), but a pixel at a
// time for every window, which lets the compiler add to several windows' sums
// with one instruction.
void orderedSums(const Image& im, int n, int x0, int count, int y0, int rows,
                 std::vector<double>& mean, std::vector<double>& variance) {
  const int together = std::max(1, kTogether / count);
  for (int first = 0; first < rows; first += together) {
    const int last = std::min(rows, first + together);
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x)
        for (int j = first; j < last; ++j) {
          const float* v = im.data + (y0 + j + y) * im.stride + x0 + x;
          double* sum = mean.data() + static_cast<size_t>(j) * count;
          double* squares = variance.data() + static_cast<size_t>(j) * count;
          for (int k = 0; k < count; ++k) sum[k] += v[k];
          for (int k = 0; k < count; ++k) squares[k] += v[k] * v[k];
        }
  }
}

// The same sums, slid along: sums over n pixels of each column gain the row
// that enters and lose the row that leaves, and each window's sum does the
// same with columns. Each is made of at most n * n + n values or squares on
// the way.
void slidingSums(const Image& im, int n, int x0, int count, int y0, int rows, Scratch& s,
                 std::vector<double>& mean, std::vector<double>& variance) {
  const int width = count + n - 1;
  s.columns.assign(width, 0.0);
  s.columnSquares.assign(width, 0.0);
  double* column = s.columns.data();
  double* columnSquares = s.columnSquares.data();
  for (int y = 0; y < n; ++y) {
    const float* v = im.data + (y0 + y) * im.stride + x0;
    for (int x = 0; x < width; ++x) column[x] += v[x];
    for (int x = 0; x < width; ++x) columnSquares[x] += v[x] * v[x];
  }
  for (int j = 0; j < rows; ++j) {
    if (j > 0) {  // each value on its own: in - out as floats would round
      const float* in = im.data + (y0 + j + n - 1) * im.stride + x0;
      const float* out = im.data + (y0 + j - 1) * im.stride + x0;
      for (int x = 0; x < width; ++x) column[x] = column[x] + in[x] - out[x];
      for (int x = 0; x < width; ++x)
        columnSquares[x] = columnSquares[x] + in[x] * in[x] - out[x] * out[x];
    }
    double* sum = mean.data() + static_cast<size_t>(j) * count;
    double* squares = variance.data() + static_cast<size_t>(j) * count;
    double window = 0, windowSquares = 0;
    for (int x = 0; x < n; ++x) {
      window += column[x];
      windowSquares += columnSquares[x];
    }
    sum[0] = window;
    squares[0] = windowSquares;
    for (int k = 1; k < count; ++k) {
      window = window + column[k + n - 1] - column[k - 1];
      windowSquares = windowSquares + columnSquares[k + n - 1] - columnSquares[k - 1];
      sum[k] = window;
      squares[k] = windowSquares;
    }
  }
}

// The mean and variance of each of those windows, as correlate() has them for
// a pair with nothing left out: from sliding sums when they cannot round,
// else from ordered ones.
void windowStats(const Image& im, int n, int x0, int count, int y0, int rows, Scratch& s,
                 std::vector<double>& mean, std::vector<double>& variance) {
  mean.assign(static_cast<size_t>(rows) * count, 0.0);      // first the sums
  variance.assign(static_cast<size_t>(rows) * count, 0.0);  // and the sums of squares
  if (sumsExact(im, x0, count + n - 1, y0, rows + n - 1, n * n + n))
    slidingSums(im, n, x0, count, y0, rows, s, mean, variance);
  else
    orderedSums(im, n, x0, count, y0, rows, mean, variance);
  // One copy for both, so both get the same instructions (on ARM64 the
  // compiler may fuse the multiply and subtract).
  const double pixels = static_cast<double>(n) * n;
  for (size_t i = 0; i < mean.size(); ++i) {
    mean[i] = mean[i] / pixels;
    variance[i] = std::max(0.0, variance[i] / pixels - mean[i] * mean[i]);
  }
}

void windowProducts(const Image& l, const Image& r, const Pass& p, int dA, int count, int ry0,
                    int ryCount, Scratch& s) {
  const int n = p.n;
  // The sums of products. Every row is laid out by disparity first, each of
  // its pixels twice: pixel x of disparity (dA + i)'s window is element
  // i - 2x of the left window's row (from its end) and i + 2x of the right
  // one's, so one run over the elements adds that pixel's product to every
  // disparity's sum.
  const int centre = l.width / 2 - n / 2 + p.sx, back = 2 * (n - 1), length = count + back;
  s.leftRows.resize(static_cast<size_t>(n) * length);
  for (int y = 0; y < n; ++y)
    for (int i = 0; i < length; ++i)
      s.leftRows[y * length + i] = l.at(centre - ((dA + i - back) >> 1), p.y0 + y);
  s.rightRows.resize(static_cast<size_t>(ryCount + n - 1) * length);
  for (int y = 0; y < ryCount + n - 1; ++y)
    for (int i = 0; i < length; ++i)
      s.rightRows[y * length + i] = r.at(centre + ((dA + i + 1) >> 1), ry0 + y);
  s.products.assign(static_cast<size_t>(ryCount) * count, 0.0);
  for (int j = 0; j < ryCount; ++j) {
    double* sum = s.products.data() + static_cast<size_t>(j) * count;
    for (int y = 0; y < n; ++y) {
      const float* a = s.leftRows.data() + y * length + back;
      const float* b = s.rightRows.data() + (j + y) * length;
      // At the default accuracy the coarse row is 13 pixels and the fine
      // row 26. Store each disparity's sum just once per 13 pixels, then
      // in fours for shorter runs. Keep correlate()'s order: each product
      // rounds to float before the double add.
      int x = 0;
      for (; x + 12 < n; x += 13)
        for (int i = 0; i < count; ++i) {
          const int u = i - 2 * x, v = i + 2 * x;
          double value = sum[i];
          for (int k = 0; k < 13; ++k) value += a[u - 2 * k] * b[v + 2 * k];
          sum[i] = value;
        }
      for (; x + 3 < n; x += 4)
        for (int i = 0; i < count; ++i) {
          const int u = i - 2 * x, v = i + 2 * x;
          sum[i] = sum[i] + a[u] * b[v] + a[u - 2] * b[v + 2] +
                   a[u - 4] * b[v + 4] + a[u - 6] * b[v + 6];
        }
      for (; x < n; ++x)
        for (int i = 0; i < count; ++i) sum[i] += a[i - 2 * x] * b[i + 2 * x];
    }
  }
}

// correlate() for every pair of a pass: its score in `scores` (-2: no valid
// window) and, if asked, its spread in `spreads` (-1: no valid window), at
// (d - dLow) * (dyHigh - dyLow + 1) + dy - dyLow. The same values, because
// each sum is either added up in the same order or cannot round. A pair with
// nothing left out, as nearly all are, needs only the sum of its products: its
// windows' means and variances are shared with the other pairs they are part
// of. One with clear pixels is left to correlate().
void correlateAll(const Image& l, const Image& r, const Pass& p, Scratch& s,
                  std::vector<float>& scores, std::vector<float>* spreads) {
  const int n = p.n, rows = p.dyHigh - p.dyLow + 1;
  scores.assign(static_cast<size_t>(std::max(0, p.dHigh - p.dLow + 1)) * std::max(0, rows), -2.0f);
  if (spreads) spreads->assign(scores.size(), -1.0f);
  // The pairs inside the patch: disparities dA..dB at row offsets dyA..dyB.
  auto inside = [&](int d) {
    const int lx = leftCorner(l.width, d, n, p.sx), rx = rightCorner(l.width, d, n, p.sx);
    return lx >= 0 && rx >= 0 && lx + n <= l.width && rx + n <= r.width;
  };
  int dA = p.dLow, dB = p.dHigh;
  while (dA <= dB && !inside(dA)) ++dA;
  while (dB >= dA && !inside(dB)) --dB;
  const int dyA = std::max(p.dyLow, -p.y0), dyB = std::min(p.dyHigh, r.height - n - p.y0);
  if (dA > dB || dyA > dyB || p.y0 < 0 || p.y0 + n > l.height) return;
  const int count = dB - dA + 1, ry0 = p.y0 + dyA, ryCount = dyB - dyA + 1;
  // The left windows move left as the disparity grows, the right ones right.
  const int lx0 = leftCorner(l.width, dB, n, p.sx),
            lxCount = leftCorner(l.width, dA, n, p.sx) - lx0 + 1;
  const int rx0 = rightCorner(l.width, dA, n, p.sx),
            rxCount = rightCorner(l.width, dB, n, p.sx) - rx0 + 1;
  excluded(l, n, lx0, lxCount, p.y0, 1, s.summed, s.leftExcluded);
  excluded(r, n, rx0, rxCount, ry0, ryCount, s.summed, s.rightExcluded);
  // If either eye has no complete window, no pair below can use these
  // sums. Near a mask edge this often saves the entire fine pass's batch.
  auto hasFull = [](const std::vector<int>& counts) {
    return std::find(counts.begin(), counts.end(), 0) != counts.end();
  };
  if (hasFull(s.leftExcluded) && hasFull(s.rightExcluded)) {
    windowStats(l, n, lx0, lxCount, p.y0, 1, s, s.leftMean, s.leftVariance);
    windowStats(r, n, rx0, rxCount, ry0, ryCount, s, s.rightMean, s.rightVariance);
    windowProducts(l, r, p, dA, count, ry0, ryCount, s);
  }

  const double pixels = static_cast<double>(n) * n;
  for (int j = 0; j < ryCount; ++j)
    for (int i = 0; i < count; ++i) {
      const int d = dA + i;
      const int lx = leftCorner(l.width, d, n, p.sx), rx = rightCorner(l.width, d, n, p.sx);
      const size_t left = lx - lx0, right = static_cast<size_t>(j) * rxCount + rx - rx0;
      const size_t at = static_cast<size_t>(d - p.dLow) * rows + dyA + j - p.dyLow;
      const int out = std::max(s.leftExcluded[left], s.rightExcluded[right]);
      if (out == 0) {
        // As correlate() ends.
        const double vl = s.leftVariance[left], vr = s.rightVariance[right];
        const double denominator = std::sqrt(vl * vr);
        scores[at] = denominator > 1e-10
                         ? static_cast<float>((s.products[static_cast<size_t>(j) * count + i] / pixels -
                                               s.leftMean[left] * s.rightMean[right]) /
                                              denominator)
                         : 0.0f;
        if (spreads) (*spreads)[at] = static_cast<float>(std::sqrt(std::min(vl, vr)));
      } else if (2 * out <= n * n) {  // else one is outside the picture, or mostly clear
        const Correlation c = correlate(l, r, lx, p.y0, rx, ry0 + j, n);
        if (c.valid) {
          scores[at] = c.score;
          if (spreads) (*spreads)[at] = c.spread;
        }
      }
    }
}

// Counts for a row of n×n windows. Add each row to the column totals
// (several columns at once), then slide a sum across them. Keep just those
// columns from one row of windows to the next: most searches stop at the
// centre, without ever needing the rest of the patch.
class CoverageRow {
 public:
  CoverageRow(const Image& im, int n) : im_(im), n_(n) {}

  bool mark(int y, int limit, std::vector<char>& ok) {
    if (columns_.empty() || y < top_ || y >= top_ + n_) {
      columns_.assign(im_.width, 0);
      for (int j = y; j < y + n_; ++j) add(j, 1);
    } else {
      for (int j = top_; j < y; ++j) {
        add(j, -1);
        add(j + n_, 1);
      }
    }
    top_ = y;
    int sum = 0;
    for (int x = 0; x < n_; ++x) sum += columns_[x];
    ok[0] = sum <= limit;
    bool any = ok[0];
    for (int x = 1; x + n_ <= im_.width; ++x) {
      sum += columns_[x + n_ - 1] - columns_[x - 1];
      any |= ok[x] = sum <= limit;
    }
    return any;
  }

 private:
  void add(int y, int sign) {
    const float* v = im_.data + y * im_.stride;
    const int outside = n_ * n_ + 1;  // one outside pixel rules out the window
    for (int x = 0; x < im_.width; ++x)
      columns_[x] += sign * ((v[x] == kClear) + (v[x] == kOutside) * outside);
  }

  Image im_;
  int n_, top_ = 0;
  std::vector<int> columns_;
};

// Passthrough: where the match sees video. A near object is seen half its
// disparity to either side, so a spot shows video if at some disparity both
// eyes' n×n windows are inside the picture and mostly not clear: the centre
// (at most half clear), or else the nearest offset (sx, sy) within `reach`
// pixels, in steps of f (at most kReachClear clear). Skip rows without a
// window of video in either eye.
enum class Spot { Centre, Moved, None };
Spot findVideo(const Image& l, const Image& r, int n, int low, int high, int reach, int f,
               int& sx, int& sy) {
  const int centre = (l.height - n) / 2;
  CoverageRow left(l, n), right(r, n);
  // Which windows of the row offset dy are video in each eye, by left corner.
  std::vector<char> lok(l.width), rok(l.width);
  auto rowHasVideo = [&](int dy, int limit) {
    return left.mark(centre + dy, limit, lok) && right.mark(centre + dy, limit, rok);
  };
  auto video = [&](int dx, int every) {
    for (int d = low; d <= high; d += every) {
      const int lx = leftCorner(l.width, d, n, dx), rx = rightCorner(l.width, d, n, dx);
      if (lx >= 0 && rx >= 0 && lx + n <= l.width && rx + n <= l.width && lok[lx] && rok[rx])
        return true;
    }
    return false;
  };
  if (rowHasVideo(0, n * n / 2) && video(0, 1)) return Spot::Centre;
  if (!reach) return Spot::None;
  const int limit = static_cast<int>(kReachClear * n * n), start = reach / f * f;
  int best = reach * reach + 1;
  for (int dy = -start; dy <= start; dy += f) {
    if (dy * dy >= best || !rowHasVideo(dy, limit)) continue;
    for (int dx = -start; dx <= start; dx += f) {
      const int d2 = dx * dx + dy * dy;
      if (d2 < best && video(dx, f)) best = d2, sx = dx, sy = dy;
    }
  }
  return best <= reach * reach ? Spot::Moved : Spot::None;
}

// The best score per disparity over a range of vertical offsets, its peak and
// the best other peak, clearly apart from it.
struct Curve {
  std::vector<float> score;  // -2: no valid window
  std::vector<int> dy;
  int best = -1;
  float second = -1;
};

Curve bestPerDisparity(const std::vector<float>& table, int disparities, int rows, int dyLow,
                       int dyHigh, int slack) {
  Curve c;
  c.score.assign(disparities, -2.0f);
  c.dy.assign(disparities, 0);
  for (int i = 0; i < disparities; ++i) {
    for (int dy = std::max(dyLow, -slack); dy <= std::min(dyHigh, slack); ++dy) {
      const float s = table[i * rows + dy + slack];
      if (s > c.score[i]) c.score[i] = s, c.dy[i] = dy;
    }
    if (c.score[i] > -2.0f && (c.best < 0 || c.score[i] > c.score[c.best])) c.best = i;
  }
  for (int i = 1; i + 1 < disparities; ++i)
    if (std::abs(i - c.best) > 2 && c.score[i] >= c.score[i - 1] && c.score[i] >= c.score[i + 1])
      c.second = std::max(c.second, c.score[i]);
  return c;
}

DepthEstimate match(const Image& l, const Image& r, int window, int low, int high, float step,
                    float alpha, float beta, float baseline, bool masked, int reach,
                    VerticalOffset& vertical, Scratch& s, float held = 0) {
  DepthEstimate e;
  const int f = coarseFactor(window);
  // Passthrough shows the room through most of the target's window: the
  // nearest spot within reach that shows the video, or nothing to focus on.
  int sx = 0, sy = 0;
  if (masked) {
    const Spot spot = findVideo(l, r, window, low, high, reach, f, sx, sy);
    if (spot == Spot::None) {
      e.status = DepthStatus::Clear;
      return e;
    }
    e.reachAlpha = sx * step;
    e.reachBeta = sy * step;
    alpha += e.reachAlpha;
    beta += e.reachBeta;
  }
  // Coarse: every disparity and vertical offset, at half resolution or, for
  // fine patches, a quarter (the vertical search would cost too much there).
  const int cw = l.width / f, ch = l.height / f;
  const int cn = window / f, cy = (ch - cn) / 2 + sy / f, csx = sx / f;
  const int slack = ((l.height - 2 * reach - window) / 2 - f) / f;
  const int cLow = low >= 0 ? low / f : -((-low + f - 1) / f), cHigh = (high + f - 1) / f;
  // Keep the patch coordinates, but reduce only where a window can go.
  // Only the right eye moves vertically. Positive disparity moves the left
  // window left and the right one right. In the other direction the anchor
  // check can move either window by the full negative disparity.
  const int cCentre = cw / 2 - cn / 2 + csx, back = std::max(0, -cLow);
  const Image cl = shrink(l, f, {0, std::min(cw, cCentre + cn + back), cy, cy + cn}, s.left, s);
  const Image cr = shrink(r, f, {std::max(0, cCentre - back), cw, cy - slack, cy + cn + slack},
                          s.right, s);
  const int disparities = cHigh - cLow + 1, rows = 2 * slack + 1;
  const std::vector<float>& table = s.scores;
  correlateAll(cl, cr, {cn, cy, csx, cLow, cHigh, -slack, slack}, s, s.scores, nullptr);
  // The whole vertical range finds the video's offset; once it is known, only
  // a band around it is searched (along a straight edge, a free vertical
  // offset matches at many disparities).
  const Curve wide = bestPerDisparity(table, disparities, rows, -slack, slack, slack);
  if (wide.best < 0) return e;  // Edge
  const float u = std::cos(alpha) / std::sin(alpha) * std::cos(beta);
  if (wide.score[wide.best] >= kLearnCorrelation &&
      wide.score[wide.best] - wide.second >= kLearnMargin)
    vertical.add(u, f * wide.dy[wide.best] * step);
  Curve narrow;
  if (vertical.samples >= kLearnSamples) {
    const int centre = static_cast<int>(std::lround(vertical.predict(u) / (f * step)));
    const int band = static_cast<int>(std::ceil(kVerticalBand / (f * step)));
    narrow = bestPerDisparity(table, disparities, rows, centre - band, centre + band, slack);
  }
  const Curve& use = narrow.best >= 0 ? narrow : wide;
  // Windows half a disparity to either side of the target often agree by
  // chance where the picture is smooth, wherever the target is. So each
  // disparity must also hold with one eye's window on the target itself (the
  // other one a whole disparity away), for the better of both eyes: the
  // lower of both scores counts.
  auto cost = [&](float disparity) {
    return disparity < vertical.beyond - kBeyondFree ? kBeyondCost : 0.0f;
  };
  // That can only lower a score, so the disparities are taken best first,
  // and those too far below the best one to matter (kNoMatter) keep theirs.
  std::vector<float>& curve = s.curve;
  std::vector<int>& order = s.order;
  curve.assign(disparities, -2.0f);
  order.clear();
  for (int i = 0; i < disparities; ++i) {
    if (use.score[i] <= -2.0f) continue;
    curve[i] = use.score[i] - cost((i + cLow) * f * step);
    order.push_back(i);
  }
  auto above = [&](int a, int b) { return curve[a] > curve[b] || (curve[a] == curve[b] && a < b); };
  std::sort(order.begin(), order.end(), above);
  int best = -1;
  for (int i : order) {
    if (best >= 0 && curve[i] < curve[best] - kNoMatter) break;
    const int d = i + cLow;
    const float anchor = anchoredScore(cl, cr, cCentre, cy, cy + use.dy[i], d, cn, use.score[i]);
    curve[i] = anchor == kTooNear ? curve[i] - kUnanchored
                                  : std::min(curve[i], anchor - cost(d * f * step));
    if (best < 0 || above(i, best)) best = i;
  }

  // The coarse curve's peaks that come near its best one, best first. Its
  // small windows often score unrelated places as high as the right one: each
  // is measured again at full resolution, which tells them apart.
  int peaks[kMaxPeaks];
  int peakCount = 0;
  peaks[peakCount++] = best;
  while (peakCount < kMaxPeaks) {
    int next = -1;
    for (int i = 1; i + 1 < disparities; ++i) {
      if (curve[i] < curve[i - 1] || curve[i] < curve[i + 1]) continue;
      if (curve[i] < curve[best] - kRivalMargin) continue;
      bool apart = true;
      for (int k = 0; k < peakCount; ++k) apart &= std::abs(i - peaks[k]) > 2;
      if (apart && (next < 0 || curve[i] > curve[next])) next = i;
    }
    if (next < 0) break;
    peaks[peakCount++] = next;
  }

  // Fine: full resolution around a coarse peak.
  const int n = window, y0 = (l.height - n) / 2 + sy;
  struct Fine {
    float score = -2, spread = 0, sub = 0;
    int d = 0, dy = 0;
  };
  auto refine = [&](int peak) {
    Fine fine;
    const int around = f * (peak + cLow);
    const int dLow = std::max(low, around - f - 1), dHigh = std::min(high, around + f + 1);
    const int dyLow = f * use.dy[peak] - f, dyHigh = f * use.dy[peak] + f,
              fineRows = dyHigh - dyLow + 1;
    correlateAll(l, r, {n, y0, sx, dLow, dHigh, dyLow, dyHigh}, s, s.fine, &s.spreads);
    for (int d = dLow; d <= dHigh; ++d)
      for (int dy = dyLow; dy <= dyHigh; ++dy) {
        const size_t at = static_cast<size_t>(d - dLow) * fineRows + dy - dyLow;
        if (s.spreads[at] >= 0 && s.fine[at] > fine.score) {
          fine.score = s.fine[at];
          fine.d = d;
          fine.dy = dy;
          fine.spread = s.spreads[at];
        }
      }
    if (fine.score < -1) return fine;
    auto scoreAt = [&](int d) {
      if (d >= dLow && d <= dHigh) {
        const size_t at = static_cast<size_t>(d - dLow) * fineRows + fine.dy - dyLow;
        return s.spreads[at] >= 0 ? s.fine[at] : std::numeric_limits<float>::quiet_NaN();
      }
      const Correlation c = correlate(l, r, leftCorner(l.width, d, n, sx), y0,
                                      rightCorner(l.width, d, n, sx), y0 + fine.dy, n);
      return c.valid ? c.score : std::numeric_limits<float>::quiet_NaN();
    };
    const float before = scoreAt(fine.d - 1), after = scoreAt(fine.d + 1);
    if (!std::isnan(before) && !std::isnan(after)) {
      const float curvature = before - 2 * fine.score + after;
      if (curvature < -1e-6f)
        fine.sub = std::clamp(0.5f * (before - after) / curvature, -0.5f, 0.5f);
    }
    return fine;
  };
  // As the coarse curve: one eye's window on the target itself, within a
  // pixel of the disparity.
  auto anchored = [&](const Fine& fine) {
    float score = kTooNear;
    bool none = false;
    const int centre = l.width / 2 - n / 2 + sx;
    for (int o : {0, -1, 1}) {
      const float at = anchoredScore(l, r, centre, y0, y0 + fine.dy, fine.d + o, n, fine.score);
      if (at == kNoAnchor) none = true;
      else score = std::max(score, at);
      if (score >= fine.score) break;
    }
    return score > kTooNear || !none ? score : kNoAnchor;
  };
  // matched: how well the windows either side of the target match there
  // (kUnanchored less where no anchored pair fits: matches that near are
  // mostly chance ones); score: that and the anchored match, which chooses
  // between peaks.
  struct Found {
    Fine fine;
    float matched = -2, score = -2;
    int peak = 0;
  };
  Found found[kMaxPeaks], chosen;
  int foundCount = 0;
  for (int k = 0; k < peakCount; ++k) {
    Found at{refine(peaks[k]), -2, -2, peaks[k]};
    if (at.fine.score < -1) continue;
    const float anchor = anchored(at.fine), less = cost(at.fine.d * step);
    at.matched = at.fine.score - less - (anchor == kTooNear ? kUnanchored : 0.0f);
    at.score = anchor == kTooNear ? at.matched : std::min(at.matched, anchor - less);
    found[foundCount++] = at;
    if (at.score > chosen.score) chosen = at;
  }
  if (foundCount == 0) return e;  // Edge
  // The best other peak, at full resolution. Another depth only: not one
  // near the chosen peak, nor one the coarse curve reaches without a dip
  // (the same broad peak of something with no fine detail).
  float second = -1;
  for (int k = 0; k < foundCount; ++k) {
    const float apart = std::abs(found[k].fine.d - chosen.fine.d) * step;
    if (apart <= std::max({2 * f * step, kSameAngle,
                           kSameShare * std::abs(chosen.fine.d * step)}))
      continue;
    float dip = 2;
    for (int i = std::min(found[k].peak, chosen.peak); i <= std::max(found[k].peak, chosen.peak);
         ++i)
      dip = std::min(dip, curve[i]);
    if (curve[chosen.peak] - dip < kValley) continue;
    second = std::max(second, found[k].score);
  }
  const float fineBest = chosen.score, spread = chosen.fine.spread, sub = chosen.fine.sub;
  const int fineD = chosen.fine.d;
  e.distance = distanceFromDisparity(alpha, (fineD + sub) * step, baseline);

  if (spread < kMinSpread) {
    e.status = DepthStatus::Blank;
    return e;
  }
  // A thing nearer than the background beside it can match well without
  // the anchored windows, which then look past it.
  if (chosen.matched < kMinCorrelation) {
    e.status = DepthStatus::Mismatch;
    return e;
  }
  if (second > fineBest - kUniqueMargin) {
    // Several depths fit, which keeps the focus where it is. But if where it
    // is (held) is not one of them, and nearer than the best fit, staying is
    // the one answer known to be wrong: the best fit is taken. Only towards
    // far: a wrong far focus on a near thing is the lesser mistake.
    const float at = held > 0 ? disparityAt(alpha, 0.5f * baseline / std::tan(held), baseline) : 0;
    bool ruledOut = false;
    if (held > 0 && fineBest >= kHeldCorrelation && fineD * step < at) {
      const float same = std::max(kSameAngle, kSameShare * at);
      const int from = static_cast<int>(std::floor((at - same) / (f * step))) - cLow,
                to = static_cast<int>(std::ceil((at + same) / (f * step))) - cLow;
      float fits = -2;
      for (int i = std::max(from, 0); i <= std::min(to, disparities - 1); ++i)
        fits = std::max(fits, curve[i]);
      ruledOut = fits < curve[chosen.peak] - kHeldMargin;
    }
    if (!ruledOut) {
      e.status = DepthStatus::Ambiguous;
      return e;
    }
  }
  if (fineBest >= kLearnCorrelation && fineBest - second >= kLearnMargin)
    vertical.addBeyond((fineD + sub) * step);
  e.confidence = std::clamp((fineBest - kMinCorrelation) / 0.4f, 0.0f, 1.0f) *
                 std::clamp((fineBest - second) / 0.3f, 0.0f, 1.0f) *
                 std::clamp(spread / 0.04f, 0.0f, 1.0f);
  e.status = DepthStatus::Ok;
  return e;
}

}  // namespace

void VerticalOffset::add(float su, float sv) {
  w = w * kLearnDecay + 1;
  u = u * kLearnDecay + su;
  v = v * kLearnDecay + sv;
  uu = uu * kLearnDecay + su * su;
  uv = uv * kLearnDecay + su * sv;
  ++samples;
}

void VerticalOffset::addBeyond(float disparity) {
  if (disparity >= beyond) return;
  if (pending < 0 && std::abs(disparity - pending) < kDegree)
    beyond = std::max(disparity, pending);
  pending = disparity;
}

float VerticalOffset::predict(float at) const {
  if (w <= 0) return 0;
  const double mu = u / w, mv = v / w, var = uu / w - mu * mu;
  const double roll =
      var < kMinRollSpread ? 0.0 : std::clamp((uv / w - mu * mv) / var, -kMaxRoll, kMaxRoll);
  return static_cast<float>(mv + roll * (at - mu));
}

float candidateAngle(float distance, float baseline, int accuracy) {
  const float step = kAngleRange / accuracy;
  const float angle = std::isfinite(distance) && distance > 0
                          ? std::atan(0.5f * baseline / distance)
                          : 0.0f;
  const int bin =
      std::clamp(static_cast<int>(std::lround((angle - kAngleStart) / step)), 0, 64 * accuracy - 1);
  return kAngleStart + bin * step;
}

GlDepth::~GlDepth() {
  if (fence_) glDeleteSync(fence_);
  if (pbo_) glDeleteBuffers(1, &pbo_);
  if (fbo_) glDeleteFramebuffers(1, &fbo_);
  if (target_) glDeleteTextures(1, &target_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  if (sampler_) glDeleteSamplers(1, &sampler_);
  if (program_) glDeleteProgram(program_);
}

bool GlDepth::init(int width, int rows) {
  program_ = compileProgram(kVertex, kFragment);
  if (!program_) return false;
  uTex_ = glGetUniformLocation(program_, "uTex");
  uMode_ = glGetUniformLocation(program_, "uMode");
  uRect_ = glGetUniformLocation(program_, "uRect");
  uStart_ = glGetUniformLocation(program_, "uStart");
  uStep_ = glGetUniformLocation(program_, "uStep");
  uProjection_ = glGetUniformLocation(program_, "uProjection");
  uFisheyeFov_ = glGetUniformLocation(program_, "uFisheyeFov");
  uFlip_ = glGetUniformLocation(program_, "uFlip");
  uEyeScale_ = glGetUniformLocation(program_, "uEyeScale");
  uEyeOffset_ = glGetUniformLocation(program_, "uEyeOffset");
  uAlphaPacked_ = glGetUniformLocation(program_, "uAlphaPacked");
  uAlphaCenter_ = glGetUniformLocation(program_, "uAlphaCenter");
  uAlphaScale_ = glGetUniformLocation(program_, "uAlphaScale");
  uGreenKey_ = glGetUniformLocation(program_, "uGreenKey");
  uKeyCut_ = glGetUniformLocation(program_, "uKeyCut");
  uKey_ = glGetUniformLocation(program_, "uKey");
  glGenVertexArrays(1, &vao_);
  // The patch is coarser than the video: it is read through the mipmaps even
  // while the video itself is shown from its full-size level (Video mipmaps off).
  glGenSamplers(1, &sampler_);
  glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenTextures(1, &target_);
  glBindTexture(GL_TEXTURE_2D, target_);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, width, rows);
  glBindTexture(GL_TEXTURE_2D, 0);
  glGenFramebuffers(1, &fbo_);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_, 0);
  const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!complete) return false;
  glGenBuffers(1, &pbo_);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
  glBufferData(GL_PIXEL_PACK_BUFFER, sizeof(float) * width * rows, nullptr, GL_STREAM_READ);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  return true;
}

DepthPatchDrawer* GlDepth::source(const DepthRequest& request) {
  request_ = &request;
  return request.texture ? this : nullptr;
}

bool GlDepth::draw(const DepthPatch& patch) {
  if (request_->prepareRead && !request_->prepareRead()) return false;
  const int width = patch.width, height = patch.height;
  const bool sbs = patch.sbs;
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glUseProgram(program_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, request_->texture);
  glBindSampler(0, sampler_);
  glBindVertexArray(vao_);
  glUniform1i(uTex_, 0);
  glUniform1f(uStep_, patch.step);
  glUniform1i(uProjection_, patch.projection);
  glUniform1f(uFisheyeFov_, patch.fisheyeFov);
  glUniform1i(uFlip_, patch.flip);
  glUniform2f(uEyeScale_, sbs ? 0.5f : 1.0f, sbs ? 1.0f : 0.5f);
  glUniform1i(uAlphaPacked_, patch.alphaPacked);
  glUniform2f(uAlphaScale_, patch.alphaScale[0], patch.alphaScale[1]);
  glUniform1f(uGreenKey_, patch.greenKey);
  glUniform1f(uKeyCut_, patch.keyCut);
  glUniform3fv(uKey_, 1, request_->seeThrough.keyColour);
  // Both eyes over the same angles; rows 0.. left, then right (each point's
  // pair, DepthPatch), then the thumbnail.
  for (int part = 0; part < 2 * patch.points; ++part) {
    const int point = part / 2, eye = part % 2;
    const int x = point % patch.columns * width, y = (point / patch.columns * 2 + eye) * height;
    glUniform2fv(uStart_, 1, patch.starts[point].data());
    glViewport(x, y, width, height);
    glUniform4f(uRect_, static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                static_cast<float>(height));
    glUniform2f(uEyeOffset_, sbs ? 0.5f * eye : 0.0f, sbs ? 0.0f : 0.5f * eye);
    glUniform2f(uAlphaCenter_, eye == 0 ? 0.5f : 0.0f, 0.0f);  // as SceneRenderer
    glUniform1i(uMode_, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  if (patch.thumbnail) {
    glViewport(0, patch.eyeRows(), DepthEstimator::kThumbW, DepthEstimator::kThumbH);
    glUniform4f(uRect_, 0.0f, static_cast<float>(patch.eyeRows()), DepthEstimator::kThumbW,
                DepthEstimator::kThumbH);
    glUniform2f(uEyeOffset_, 0.0f, 0.0f);
    glUniform1i(uMode_, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  glBindVertexArray(0);
  glBindSampler(0, 0);

  const int rows = patch.eyeRows() + (patch.thumbnail ? DepthEstimator::kThumbH : 0);
  bytes_ = static_cast<size_t>(patch.imageWidth()) * rows * sizeof(float);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glReadPixels(0, 0, patch.imageWidth(), rows, GL_RED, GL_FLOAT, nullptr);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  fence_ = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);  // flushed with the frame
  return true;
}

bool GlDepth::ready() {
  if (!fence_) return false;
  const GLenum state = glClientWaitSync(fence_, 0, 0);
  if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED) return false;
  glDeleteSync(fence_);
  fence_ = nullptr;
  return true;
}

const float* GlDepth::values() {
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
  mapped_ = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, bytes_, GL_MAP_READ_BIT);
  return static_cast<const float*>(mapped_);
}

void GlDepth::release() {
  if (mapped_) glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
  mapped_ = nullptr;
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

DepthEstimator::~DepthEstimator() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    quit_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
}

bool DepthEstimator::init() {
  if (!gl_.init(kMaxWidth, kMaxHeight)) return false;
  thread_ = std::thread([this] { work(); });
  return true;
}

void DepthEstimator::forgetVideo() {
  forgetScene_ = true;
  forgetVideo_ = true;
}

bool DepthEstimator::request(const DepthRequest& q) {
  const bool menu = q.menu != nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    // The menu needs this frame's; a focus measurement being matched is
    // dropped for it, and the focus asks again.
    const bool replace = menu && stage_ == Stage::Working && working_ == Kind::Focus;
    if (stage_ != Stage::Idle && !replace) return false;
  }
  Job job;
  job.kind = menu ? Kind::Menu : Kind::Focus;
  job.points = menu ? static_cast<int>(q.menu->size()) : 1;
  for (int i = 0; i < job.points; ++i)
    epipolarAngles(normalize(menu ? (*q.menu)[i] : q.direction), job.angles[i][0], job.angles[i][1]);
  job.result.tag = q.tag;
  // Scene cuts and other videos are the focus's to tell.
  job.forget = !menu && forgetScene_;
  job.forgetVideo = !menu && forgetVideo_;
  job.useFocusAlignment = q.useFocusAlignment && !forgetVideo_;
  DepthPatchDrawer* drawer = q.drawer ? q.drawer : gl_.source(q);
  // The menu's points too near the edge are left out by the worker.
  if ((!menu && std::sin(job.angles[0][0]) < kMinSinAlpha) || !drawer) {
    std::lock_guard<std::mutex> lock(mutex_);
    // A menu draw goes through the same worker before the next focus
    // draw can overwrite its pixels. With no draw, retry after that read.
    if (stage_ == Stage::Working) return false;
    ++requestId_;
    job_ = job;  // status Edge
    stage_ = Stage::Ready;
    return true;
  }
  const int accuracy = std::clamp(q.accuracy, 1, 128);
  const float angleStep = kAngleRange / accuracy;
  // A wider window keeps the pixel count, and so the cost: a coarser pitch.
  const float window = q.window > 0 ? q.window : kWindowAngle;
  // The menu's coarser pitch keeps its sixteen pairs small; the focus's stays.
  const float maxStep = menu ? 2 * kMaxStep : kMaxStep;
  const float step = std::clamp(2 * angleStep, kMinStep, maxStep) * window / kWindowAngle;
  const int n = std::min(kMaxWindow, 2 * static_cast<int>(std::lround(0.5f * window / step)));
  // All candidate depths: from beyond infinity to the nearest one (6 cm at
  // a 65 mm baseline), so that depths outside the accepted range are told
  // apart from no match.
  const float nearest =
      0.5f * q.baseline / std::tan(kAngleStart + (64 * accuracy - 1) * angleStep);
  int low = static_cast<int>(std::floor(-kFarMargin / step));
  // Room on every side for the window to move off a see-through target, in
  // whole coarse pixels so that they stay aligned with the window.
  const bool masked =
      q.seeThrough.packedAlpha || q.seeThrough.greenKey > 0 || q.seeThrough.colourKey;
  const int f = coarseFactor(n);
  const int reach =
      masked && q.reach > 0
          ? f * static_cast<int>(std::ceil(std::min(q.reach, kMaxReach) / step / f))
          : 0;
  const int widest = kMaxWidth - n - 8 - 2 * reach;
  low = std::max(low, -widest);
  // Each point's search reaches its own nearest disparity; the patches all
  // take the widest's width.
  int width = 0;
  for (int i = 0; i < job.points; ++i) {
    const int high = static_cast<int>(
        std::ceil((disparityAt(job.angles[i][0], nearest, q.baseline) + kSearchMargin) / step));
    job.highs[i] = std::min(high, widest);
    const int span = std::max(std::abs(low), std::abs(job.highs[i])) + n + 8 + 2 * reach;
    job.widths[i] = std::max(span + (span & 1), kThumbW);
    width = std::max(width, job.widths[i]);
  }
  const int height = n + 2 * marginRows(step, n) + 2 * reach;
  // A cut is told from the thumbnail before it: after forgetVideo(), one at once.
  const auto now = std::chrono::steady_clock::now();
  job.thumbnail = !menu && (job.forget || (q.thumbnail && now - thumbnailAt_ >=
                                                              std::chrono::duration<double>(kThumbEvery)));
  job.columns = std::min(kMaxWidth / width, job.points);  // width <= kMaxWidth: at least one
  job.stride = width * job.columns;
  job.width = width;
  job.height = height;
  job.window = n;
  job.masked = masked;
  job.reach = reach;
  job.low = low;
  job.step = step;
  job.baseline = q.baseline;
  job.held = q.held;
  job.accuracy = accuracy;

  const bool sbs = q.format.stereo == StereoLayout::SideBySide;

  DepthPatch patch;
  patch.width = width;
  patch.height = height;
  patch.thumbnail = job.thumbnail;
  patch.points = job.points;
  patch.columns = job.columns;
  if (patch.eyeRows() > kMaxHeight) return false;
  for (int i = 0; i < job.points; ++i)
    patch.starts[i] = {job.angles[i][0] - 0.5f * width * step, job.angles[i][1] - 0.5f * height * step};
  patch.lumaOnly = menu && !masked;
  if (!menu && !masked) {
    // Positive disparities move the left window left and the right one
    // right. In the other direction even an anchored window only travels
    // -low pixels. Only the right window moves vertically. Keep two
    // coarse pixels for rounding the centres and disparity out to whole
    // blocks and for the fine pass's one-pixel neighbours.
    patch.trimColumns = std::max(0, (width - n) / 2 + low - 2 * f);
    patch.trimRows = std::max(0, (height - n) / 2 - 2 * f);
  }
  patch.step = step;
  patch.projection = isFisheye(q.format.projection) ? 2 : 0;
  patch.fisheyeFov = fisheyeDegrees(q.format.projection) * kDegree;
  patch.flip = q.flip;
  patch.sbs = sbs;
  patch.alphaPacked = maskRule(q.seeThrough);
  patch.alphaScale[0] = 0.4f * (sbs ? 0.5f : 1.0f);
  patch.alphaScale[1] = 0.4f * (sbs ? 1.0f : 0.5f);
  patch.greenKey = q.seeThrough.greenKey;
  if (q.seeThrough.colourKey) {
    if (q.drawer) patch.keyColour = q.seeThrough.packedKeyColour();  // GlDepth takes it as floats
    patch.keyCut = keyCut(q.seeThrough);
  }
  if (!drawer->draw(patch)) return false;
  if (!menu) forgetScene_ = forgetVideo_ = false;
  if (job.thumbnail) thumbnailAt_ = now;
  drawer_ = drawer;
  pending_ = std::move(job);
  std::lock_guard<std::mutex> lock(mutex_);
  ++requestId_;
  stage_ = Stage::Gpu;
  return true;
}

bool DepthEstimator::poll(DepthEstimate& out) {
  std::unique_lock<std::mutex> lock(mutex_);
  // The readback goes into the last measurement's pixels: sized already, they
  // are neither allocated nor cleared again.
  if (stage_ == Stage::Gpu && pending_.pixels.empty()) pending_.pixels.swap(job_.pixels);
  if (stage_ == Stage::Gpu && drawer_ && drawer_->ready()) {
    const float* focus = pending_.kind == Kind::Focus ? drawer_->borrowFocus() : nullptr;
    if (focus) {
      pending_.read = [focus] { return focus; };
    } else {
      const size_t count = static_cast<size_t>(pending_.stride) * pending_.rows();
      pending_.pixels.resize(count);
      if (const float* data = drawer_->values()) std::copy_n(data, count, pending_.pixels.begin());
      else pending_.pixels.assign(count, -1.0f);
      drawer_->release();
    }
    drawer_ = nullptr;
    job_ = std::move(pending_);
    working_ = job_.kind;
    stage_ = Stage::Working;
    lock.unlock();
    wake_.notify_one();
    return false;
  }
  if (stage_ != Stage::Ready) return false;
  out = job_.result;
  stage_ = Stage::Idle;
  return true;
}

void DepthEstimator::submitted(DepthPatchDrawer& drawer) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (stage_ != Stage::Gpu || drawer_ != &drawer || pending_.kind != Kind::Menu) return;
  pending_.read = drawer.workerRead();
  if (!pending_.read) return;  // poll() takes it
  drawer_ = nullptr;
  job_ = std::move(pending_);
  working_ = Kind::Menu;
  stage_ = Stage::Working;
  lock.unlock();
  wake_.notify_one();
}

void DepthEstimator::work() {
  Scratch scratch;
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    wake_.wait(lock, [this] { return quit_ || stage_ == Stage::Working; });
    if (quit_) return;
    Job job = std::move(job_);
    const uint64_t id = requestId_;
    lock.unlock();

    const bool menu = job.kind == Kind::Menu;
    const uint64_t tag = job.result.tag;
    if (job.forgetVideo) vertical_ = VerticalOffset{};
    // The menu's points don't teach the focus's offset.
    VerticalOffset menuVertical = job.useFocusAlignment ? vertical_ : VerticalOffset{};
    const float* data = job.read ? job.read() : job.pixels.data();
    for (int i = 0; data && i < job.points; ++i) {
      const float alpha = job.angles[i][0], beta = job.angles[i][1];
      if (std::sin(alpha) < kMinSinAlpha) continue;  // the menu's only: request() tells the focus's
      // The point's pair, the middle widths[i] of its patches (DepthPatch).
      const int width = job.widths[i];
      const float* pixels = data + i % job.columns * job.width +
                            i / job.columns * 2 * job.height * job.stride + (job.width - width) / 2;
      const Image left{pixels, job.stride, width, job.height};
      const Image right{pixels + job.stride * job.height, job.stride, width, job.height};
      DepthEstimate e = match(left, right, job.window, job.low, job.highs[i], job.step, alpha, beta,
                              job.baseline, job.masked, job.reach, menu ? menuVertical : vertical_,
                              scratch, job.held);
      if (e.status == DepthStatus::Ok) {
        e.angle = candidateAngle(e.distance, job.baseline, job.accuracy);
        e.distance = 0.5f * job.baseline / std::tan(e.angle);
      }
      if (!menu) {
        job.result = e;
      } else if (e.status == DepthStatus::Ok && std::isfinite(e.distance) &&
                 (job.result.status != DepthStatus::Ok || e.distance < job.result.distance)) {
        job.result.status = DepthStatus::Ok;  // the nearest
        job.result.angle = e.angle;
        job.result.distance = e.distance;
      }
    }
    job.result.tag = tag;
    if (job.forget) lastThumbnail_.clear();

    lock.lock();
    // Dropped for the menu's: not handed back, and its thumbnail not kept,
    // so that the next one still tells a cut since the one before.
    if (id != requestId_) continue;
    // The whole eye against the thumbnail before: a scene cut changes most of it.
    if (job.thumbnail) {
      std::vector<float> thumb(kThumbW * kThumbH);
      for (int y = 0; y < kThumbH; ++y)
        for (int x = 0; x < kThumbW; ++x)
          thumb[y * kThumbW + x] = data[(2 * job.height + y) * job.stride + x];
      // A readback that failed is all kOutside, which no thumbnail has: not
      // one to compare, now or with the next.
      const bool read = thumb.front() >= 0;
      if (read && lastThumbnail_.size() == thumb.size()) {
        double sum = 0;
        for (size_t i = 0; i < thumb.size(); ++i) sum += std::abs(thumb[i] - lastThumbnail_[i]);
        job.result.sceneChange = static_cast<float>(sum / thumb.size());
      }
      if (read) lastThumbnail_ = std::move(thumb);
    }
    job_ = std::move(job);
    stage_ = Stage::Ready;
  }
}
