// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>

// What the streams mpv plays tell the player. It decides how long a
// connection may stay away: only it knows whether the viewer still has
// something to watch.
struct StreamHealth {
  std::atomic<bool> failed{false};        // a read failed for good
  std::atomic<bool> reconnecting{false};  // a read waits for the server to come back
};
