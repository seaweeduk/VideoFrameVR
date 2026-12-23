// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "bars_check.h"

#include <cstdint>

// Following a video with hidden bars as it plays (picture_bars.h): what
// BarsProbe's taps of a frame say, and whether the shown part leaves the
// bars out or is the whole video frame. Plain functions.

// The probe's strips: single taps in each bar (all of it across, corners
// included), stopping short of the stored edge.
struct BarsStrip {
  // Where its taps are, in texture coordinates (row 0 at the top): x, y,
  // width, height.
  float area[4] = {};
};
struct BarsStrips {
  static constexpr int kMost = 4;  // two bars of rows and two of columns
  static constexpr int kTaps = 256;  // taps in each strip
  int count = 0;
  BarsStrip strip[kMost];
};
// For a video frame of width x height with these bars (none for nothing).
BarsStrips barsStrips(const BarDepths& depths, int width, int height);
// Where tap `i` of a strip goes on probe number `n`: the strip's area at
// the R2 sequence's point n * kTaps + i, as the probe's shaders place it.
void barsTap(const BarsStrip& strip, uint64_t n, int i, float& x, float& y);
// The R2 sequence's offset for probe `n`, which the shaders take.
void barsSeed(uint64_t n, float seed[2]);

// The levels of a tap's value: black, and a speck above it (a tap above
// that is lit).
struct BarsLevels {
  float black = 0.0f, speck = 0.0f;
};
// The taps of a frame as decoded (DirectFrame): luma above black, a share of
// the video's range.
BarsLevels decodedLevels();
// mpv's picture adjustments for the image it drew (VideoPlayer::drawnPicture).
struct DrawnPicture {
  int brightness = 0, contrast = 0;  // mpv's, -100..100
  bool tvGamma = false;              // BT.1886 drawn as sRGB
};
// What mpv makes of a grey `x` above black (a share of the range) in the
// image it draws, 0..1.
float drawnValue(float x, const DrawnPicture& picture);
// The taps of the image mpv drew: its values, the levels drawn as mpv draws
// greys.
BarsLevels drawnLevels(const DrawnPicture& picture);

// What one frame's bars say: something (more than a bar's stray share of
// its taps lit), black (no tap lit in any bar), or faint (a few lit, within
// the stray share: neither hides nor shows the bars).
enum class BarsLook { Something, Faint, Black };
// taps: strips.count rows of BarsStrips::kTaps bytes, 0..255.
BarsLook barsLook(const BarsStrips& strips, const uint8_t* taps, const BarsLevels& levels);

// The shown part of a video with hidden bars: without them, or the whole
// video frame (a taller picture, or something in a bar).
enum class BarsShown { Hidden, Whole };
// Whole: this many new frames in a row with black bars hide them again,
// whatever the picture next to them shows. With the bars black, hiding them
// loses nothing visible, and anything that lights in a bar shows the whole
// frame again at once. Not one tap lit, not the stray share, so that a
// taller picture's sparse lights (stars) aren't hidden: the taps move every
// frame, and all of 12 frames' taps missing them is unlikely.
constexpr int kBarsAgain = 12;
// The shown part after a new frame's look. `follows`: the frame is the one
// after the last looked at. `run` counts the frames in a row with black
// bars, while whole.
BarsShown nextShown(BarsShown shown, BarsLook look, bool follows, int& run);
