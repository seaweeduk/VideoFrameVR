// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>

// The colours SteamVR's theatre look takes from the picture (aurora.h), as
// SteamVR picks them: a small blurred image of the screen is split into
// four quarters, each quarter's dominant hue is picked from a histogram of
// its pixels' hues weighted by how colourful they are, kept unless another
// hue clearly beats it, and given half lightness. Only the top two quarters
// light the room, once all four have had a pick.
class RoomColour {
 public:
  // The image's side in texels (ScreenLight's readback).
  static constexpr int kSize = 64;

  // Picks the quarters' colours (all four until each has had one, then the
  // top two) from an image: kSize x kSize RGBA8
  // texels (BGRA if `bgr`), rows top first, `stride` bytes apart. A quarter
  // with no colourful pixels keeps its last pick.
  void analyse(const uint8_t* pixels, size_t stride, bool bgr);
  // Eases the two colours toward their picks, to `now` (seconds).
  void step(double now);
  bool valid() const { return seeded_; }
  // Top left (0) or top right (1), encoded RGB 0..1.
  const float* colour(int q) const { return colours_[q]; }

 private:
  static constexpr int kBins = 32;
  struct Pick {
    int winner = -1;  // the hue bin picked last, -1: none yet
    bool voted = false;  // the last image had colourful pixels
    float rgb[3] = {0, 0, 0};
    // The last winner's score over the new one's: how fast the colour
    // eases (0: no last winner).
    float ratio = 0;
  };
  void pick(Pick& p, const float* votes, const float* saturation);

  Pick picks_[4];
  float colours_[2][3] = {};
  bool seeded_ = false;
  double at_ = 0;
};
