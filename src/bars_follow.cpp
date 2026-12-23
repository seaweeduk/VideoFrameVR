// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "bars_follow.h"

#include <algorithm>
#include <cmath>

namespace {

// A bar's taps stop this many lines short of the stored edge: its blur and
// ringing are the edge's, not something in the bar.
constexpr int kShort = 6;
// The least step the taps of mpv's 8-bit image tell apart from black (its
// dither, rounding).
constexpr float kLeast = 2.0f / 255.0f;
// The R2 sequence (as HdrPeak's grid).
constexpr double kR2[2] = {0.7548776662466927, 0.5698402909980532};

// The two bars of the rows (columns: across), as fractions of the frame:
// `depth` lines of `lines` hidden at each end. A bar is tapped all the way
// across, the corners it shares with the other bars too.
void addStrips(BarsStrips& out, bool columns, int depth, int lines) {
  if (depth <= 0 || lines <= 0) return;
  const float bar = static_cast<float>(std::max(depth - kShort, 1)) / lines;
  for (const float at : {0.0f, 1.0f - bar}) {
    BarsStrip& s = out.strip[out.count++];
    const float area[4] = {columns ? at : 0.0f, columns ? 0.0f : at, columns ? bar : 1.0f, columns ? 1.0f : bar};
    std::copy_n(area, 4, s.area);
  }
}

}  // namespace

BarsStrips barsStrips(const BarDepths& depths, int width, int height) {
  BarsStrips out;
  if (width <= 0 || height <= 0) return out;
  addStrips(out, false, depths.rows, height);
  addStrips(out, true, depths.columns, width);
  return out;
}

void barsSeed(uint64_t n, float seed[2]) {
  // Probe n takes the sequence's points n * kTaps on: none of the last's.
  const double first = static_cast<double>(n % 1000000) * BarsStrips::kTaps;
  for (int k = 0; k < 2; ++k) seed[k] = static_cast<float>(std::fmod(0.5 + first * kR2[k], 1.0));
}

void barsTap(const BarsStrip& strip, uint64_t n, int i, float& x, float& y) {
  float seed[2];
  barsSeed(n, seed);
  const float fx = seed[0] + i * static_cast<float>(kR2[0]), fy = seed[1] + i * static_cast<float>(kR2[1]);
  x = strip.area[0] + (fx - std::floor(fx)) * strip.area[2];
  y = strip.area[1] + (fy - std::floor(fy)) * strip.area[3];
}

BarsLevels decodedLevels() {
  BarsLevels l;
  l.speck = static_cast<float>(bars_level::kBlack);
  return l;
}

// mpv's YUV-to-RGB matrix maps a grey's luma above black, x, to
// contrast * x + brightness (video/csputils.c: 418-419, 426-429 with
// 486-487); the image keeps 0..1 (video/out/gpu/video_shaders.c: 355, 451).
// With TV gamma, mpv linearizes BT.1886 as a 2.4 power and delinearizes
// sRGB (video_shaders.c: 364-365, 455-459); with the source's own transfer
// it converts nothing (video_shaders.c: 866-875).
float drawnValue(float x, const DrawnPicture& picture) {
  double v = (picture.contrast + 100) / 100.0 * x + picture.brightness / 100.0;
  v = std::clamp(v, 0.0, 1.0);
  if (picture.tvGamma) {
    const double linear = std::pow(v, 2.4);
    v = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
  }
  return static_cast<float>(v);
}

BarsLevels drawnLevels(const DrawnPicture& picture) {
  BarsLevels l;
  l.black = drawnValue(0.0f, picture);
  // Brightness can crush the levels to black: as black on screen.
  l.speck = std::max(drawnValue(static_cast<float>(bars_level::kBlack), picture) - l.black, kLeast);
  return l;
}

BarsLook barsLook(const BarsStrips& strips, const uint8_t* taps, const BarsLevels& levels) {
  if (strips.count == 0) return BarsLook::Faint;
  // A bar has something once more than its stray share of taps is lit, and
  // at least two.
  const int stray = std::max(1, static_cast<int>(bars_level::kStray * BarsStrips::kTaps));
  const float above = levels.black + levels.speck;
  int lit = 0;
  for (int s = 0; s < strips.count; ++s) {
    const uint8_t* row = taps + s * BarsStrips::kTaps;
    int count = 0;
    for (int i = 0; i < BarsStrips::kTaps; ++i) count += row[i] / 255.0f > above;
    if (count > stray) return BarsLook::Something;
    lit += count;
  }
  return lit == 0 ? BarsLook::Black : BarsLook::Faint;
}

BarsShown nextShown(BarsShown shown, BarsLook look, bool follows, int& run) {
  switch (shown) {
    case BarsShown::Hidden:
      run = 0;
      return look == BarsLook::Something ? BarsShown::Whole : BarsShown::Hidden;
    case BarsShown::Whole:
      if (look != BarsLook::Black) {
        run = 0;
        return BarsShown::Whole;
      }
      run = follows ? run + 1 : 1;
      if (run < kBarsAgain) return BarsShown::Whole;
      run = 0;
      return BarsShown::Hidden;
  }
  return shown;
}
