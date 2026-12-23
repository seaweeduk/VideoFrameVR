// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

// Hold back menu clicks while SteamVR's tracker has too few panel looks
// to calibrate against. Only the worker reads SteamVR's log.
class GazeGuard {
 public:
  ~GazeGuard();
  void start();  // once, where the runtime offers eye gaze

  // The running tracker's last reported count, zero without a log or fit.
  int panelLooks() const { return panelLooks_.load(std::memory_order_relaxed); }

 private:
  void run(const std::string& path);

  std::atomic<int> panelLooks_{0};
  std::thread worker_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;  // under mutex_
};
