// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>

// The colours SteamVR's theatre look takes from the picture (aurora.h), as
// SteamVR picks them: a small blurred image of the screen is split into
// four quarters, each quarter's dominant hue is picked from a histogram of
// its pixels' hues weighted by how colourful they are, kept unless another
// hue clearly beats it, and given half lightness; each quarter's colour then
// eases toward its pick. The two top quarters light the room.
class RoomColour {
 public:
  // The image's side in texels (ScreenLight's readback).
  static constexpr int kSize = 64;

  // Picks the four quarters' colours from an image: kSize x kSize RGBA8
  // texels (BGRA if `bgr`), rows top first, `stride` bytes apart. A quarter
  // with no colourful pixels keeps its last pick.
  void analyse(const uint8_t* pixels, size_t stride, bool bgr);
  // Eases each quarter's colour toward its pick, to `now` (seconds), once
  // all four have one.
  void step(double now);
  // Each quarter has a colour (they keep it for good).
  bool valid() const;
  // Quarter q's colour (0 top left, 1 top right, 2 bottom left, 3 bottom
  // right), encoded RGB 0..1.
  const float* colour(int q) const { return filters_[q].rgb; }

 private:
  static constexpr int kBins = 32;
  struct Pick {
    int winner = -1;  // the hue bin picked last, -1: none yet
    bool valid = false;
    bool voted = false;  // the last image had colourful pixels
    float rgb[3] = {0, 0, 0};
    // The last winner's score over the new one's: how fast the colour
    // eases (0: no last winner).
    float ratio = 0;
  };
  struct Filter {
    bool seeded = false;
    double at = 0;  // when it was last eased
    float rgb[3] = {0, 0, 0};
  };
  void pick(Pick& p, const float* votes, const float* saturation);

  Pick picks_[4];
  Filter filters_[4];
};
