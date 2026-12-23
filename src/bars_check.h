// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

// Bars (black rows or columns encoded around a film's picture), as a video's
// keyframes show them (VideoCheck's bars check, picture_bars.h): plain
// functions over a luma plane as decoded. Rows and columns are decided
// apart, by the same rule. Every rule errs towards finding none: a wrong
// "no bars" plays as before, a wrong depth would hide picture.

// The levels a line is read by, as shares of the video's range above its
// black level; the probe (bars_follow.h) reads its taps by them too. Settled
// on generated planes, 8 and 10 bits, both ranges (see the plan).
namespace bars_level {
// Black is within this share of the range above the video's black level ...
constexpr double kBlack = 0.02;
// ... and a black line has at most this share of its samples above it
// (compression noise, a stray speck).
constexpr double kStray = 0.005;
// Picture starts at a line this much above black, over this share of it
// (a fifth: a dark film's first line of picture is mostly dark too).
constexpr double kPicture = 0.08, kAcross = 0.2;
}  // namespace bars_level

// A luma plane, read in place: samples of `bits` bits (a byte each up to 8,
// else two), rows `stride` bytes apart, in the video's range (full, else
// limited: 16 to 235 at 8 bits).
struct LumaPlane {
  const uint8_t* data = nullptr;
  int stride = 0, width = 0, height = 0, bits = 8;
  bool fullRange = false;
};

// What one keyframe says of its rows, or of its columns: there is picture
// at an edge, black bars at both ends with picture clearly brighter just
// past them, or nothing either way (too dark, no hard edge, bars of
// different depths, too thin or too deep).
struct EdgeAnswer {
  enum class Kind { Reaches, Bars, Nothing };
  Kind kind = Kind::Nothing;
  // Bars: the lines before the picture's first at each end (black, then any
  // blur or ringing of the edge), the lesser of the two.
  int depth = 0;
};
struct KeyframeBars {
  EdgeAnswer rows, columns;
};
KeyframeBars keyframeBars(const LumaPlane& luma);

// A video's bars in video frame pixels: the rows hidden at the top and at
// the bottom, the columns at each side; 0 for none.
struct BarDepths {
  int rows = 0, columns = 0;
  bool any() const { return rows > 0 || columns > 0; }
  bool operator==(const BarDepths& o) const { return rows == o.rows && columns == o.columns; }
  bool operator!=(const BarDepths& o) const { return !(*this == o); }
};
// The video's bars once two of its keyframes agree on the depth of their
// rows' or their columns' bars (the other: as two agree on it, else none);
// none until then. The edge goes two lines inside the picture, on an even
// line: encoders blur it, and chroma has half as many lines.
std::optional<BarDepths> agreedBars(const std::vector<KeyframeBars>& keyframes);
