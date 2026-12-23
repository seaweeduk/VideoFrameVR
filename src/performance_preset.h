// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// One choice of resolution, foveation, mipmaps, anti-shimmer and sharpening
// (presets.h); Custom when they match none.
enum class PerformancePreset { Low, Balanced, High, Custom };
constexpr int kPerformancePresetCount = 3;  // Low, Balanced, High
