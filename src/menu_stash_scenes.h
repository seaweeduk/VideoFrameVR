// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the Scenes page's files share (menu_stash_scenes.cpp,
// menu_stash_filters.cpp, menu_stash_results.cpp); only they include it.

#include "menu_style.h"

#include <algorithm>

namespace scenes_page {

constexpr double kRailW = 400, kRailGap = kit::kSpace;
constexpr double kTileGap = kGalleryGap;

// The grid's tiles across, from x0 to the list's right: about 400 wide.
inline int gridColumns(double x0, double right) {
  return std::max(1, static_cast<int>((right - kScrollbarRoom - x0 + kTileGap) / (400 + kTileGap)));
}

}  // namespace scenes_page
