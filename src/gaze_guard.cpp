// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "gaze_guard.h"

#include "eye_server.h"

#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

GazeGuard::~GazeGuard() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void GazeGuard::start() {
  const std::string folder = steamvrLogFolder();
  if (folder.empty()) return;
  const auto path = std::filesystem::path(folder) / "eyetracking.txt";
  worker_ = std::thread(&GazeGuard::run, this, path.string());
}

void GazeGuard::run(const std::string& path) {
  ino_t inode = 0;
  off_t offset = 0;
  int looks = 0;
  for (;;) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) {
      offset = looks = 0;
    } else {
      if (st.st_ino != inode || st.st_size < offset) {
        inode = st.st_ino;
        offset = looks = 0;
      }
      if (st.st_size > offset) {
        std::ifstream in(path);
        in.seekg(offset);
        std::string text;
        // Leave any unfinished line for the next poll. Publish only after
        // catching up, so an older tracker in the same log can't admit clicks.
        while (std::getline(in, text) && !in.eof()) {
          offset += static_cast<off_t>(text.size()) + 1;
          if (text.find("eyetracking ") != std::string::npos &&
              text.find(" startup with PID=") != std::string::npos) {
            looks = 0;
          } else if (text.find("Usercal terms: ") != std::string::npos) {
            looks = 0;
            if (const auto at = text.find("overlay n "); at != std::string::npos)
              std::sscanf(text.c_str() + at, "overlay n %d", &looks);
          }
        }
        if (!in.eof()) offset = looks = 0;
      }
    }
    panelLooks_.store(looks, std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(mutex_);
    if (wake_.wait_for(lock, std::chrono::seconds(2), [this] { return stop_; })) return;
  }
}
