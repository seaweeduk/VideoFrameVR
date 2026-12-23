// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What Add folders' two files share: menu_setup_folders.cpp (the places,
// their trees, what was added) and menu_setup_network.cpp (a computer's
// sign-in and Add a computer, in the tree's place). Only they include it.

#include "menu_setup.h"

#include <string>

namespace setup_folders {

// The places, as the browser's navigation rows, and the box the tree (or a
// sign-in) shows in, kit::kSpace right of them.
constexpr double kNavX = setup::kLeft, kNavW = 340, kNavH = kit::kNavRowH, kNavStep = kNavH + kit::kSpacePiece;
constexpr double kPaneX = kNavX + kNavW + kit::kSpace, kPaneY = setup::kTop, kPaneR = setup::kRight,
                 kPaneB = setup::kBottom;

std::string printed(const char* format, const std::string& value);

}  // namespace setup_folders
