// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <vector>

struct AVFrame;

// Linear light as sRGB bytes: `steps` + 1 of them, from black to white.
std::vector<uint8_t> srgbBytes(int steps);

// Converts packed 32-bit pixels of a decoded photo (`format`: RGBA or BGRA,
// as given to frameScaler()) from the colours of the photo's ICC profile to
// sRGB. Colours sRGB can't show become the nearest it can, channel by
// channel. A photo without a profile, with an sRGB one, or with one that
// isn't three primaries and their curves keeps its pixels as they are.
void convertToSrgb(const AVFrame* frame, int format, std::vector<uint32_t>& pixels);
