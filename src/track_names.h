// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// What a sound or subtitle track is called, from its own title and its
// language code: "English", "English · SDH" or "English (SDH)". A code
// that isn't known stays as it is: "SDH (xx)". Empty without either.
std::string trackLabel(std::string title, const std::string& code);
