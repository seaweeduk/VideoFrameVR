// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

// One pass, independent of which setup page is open. Only created on placement.
class IntroAudio {
 public:
  static constexpr double lead = .12;  // prime the output under black
  static std::unique_ptr<IntroAudio> start();
  ~IntroAudio();
  // Publish without waiting for the audio thread. False when it has finished.
  bool follow(const Mat4& toHead);

 private:
  std::mutex mutex_;
  Mat4 toHead_;
  std::atomic<bool> stopped_{false};
  std::thread worker_;
};
