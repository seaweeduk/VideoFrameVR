// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "server_json.h"

#include <algorithm>

namespace mediabrowser {

inline double seconds(const server_json::json& row, const char* name) {
  const auto it = row.find(name);
  if (it == row.end() || !it->is_number_integer()) return -1;
  return it->get<double>() / 10000000;
}

inline void chapter(MovieTvPart& part, const server_json::json& row, double start) {
  if (part.chapters.size() >= 256 || !(start >= 0 && start < part.duration)) return;
  const auto label = server_json::text(row, "Name");
  size_t n = std::min<size_t>(label.find('\0'), 256);
  while (n && n < label.size() && (label[n] & 0xc0) == 0x80) --n;
  part.chapters.push_back({start, label.substr(0, n)});
}

inline void chapters(TitleTimeline& timeline, const MovieTvPart& part, double begin) {
  for (const auto& c : part.chapters) {
    if (timeline.chapters.size() == 256) break;
    timeline.chapters.push_back({begin + c.time, c.title});
  }
}

}  // namespace mediabrowser
