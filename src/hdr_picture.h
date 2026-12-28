// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <vector>

enum class HdrSignal { Pq, Hlg };

// Turns a small picture of an HDR (BT.2020) video, 10-bit signals as FFmpeg's
// X2RGB10LE, into the SDR one the player shows (hdr.glsl's hdrToSdr with
// hdr_peak.h's curve): sRGB, opaque, in cairo's byte order.
void toneMap(std::vector<uint32_t>& pixels, HdrSignal signal);
