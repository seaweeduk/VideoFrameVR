// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "title_timeline.h"

constexpr SkipMode kSkipModes[] = {SkipMode::Floating, SkipMode::Bar, SkipMode::Automatic, SkipMode::Off};

// The player and the saved servers use the same names on disk.
inline const char* skipModeName(SkipMode mode) {
  switch (mode) {
    case SkipMode::Floating: return "floating";
    case SkipMode::Bar: return "bar";
    case SkipMode::Automatic: return "automatic";
    case SkipMode::Off: return "off";
  }
  return "";
}

inline void parseSkipMode(const std::string& name, SkipMode& mode) {
  for (auto choice : kSkipModes)
    if (name == skipModeName(choice)) mode = choice;
}
