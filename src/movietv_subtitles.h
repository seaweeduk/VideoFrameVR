// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>

struct MovieTvFile;

// One external track. Keep the handle through asynchronous player opens
// and reopens: after the last release the descriptor number can be reused.
class MovieTvSubtitle {
 public:
  // Share one budget across a movie's tracks on the resolving worker.
  // Try the selected track first. Even failed requests cost an attempt.
  struct Budget {
    unsigned attempts = 12;
    size_t bytes = 64u << 20;
    std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
  };

  // Worker only. Null on cancellation, failure or an unsupported format.
  static std::shared_ptr<const MovieTvSubtitle> open(const MovieTvFile& file, const std::string& codec,
                                                    const std::atomic<bool>& cancel, Budget& budget);
  static std::shared_ptr<const MovieTvSubtitle> open(const MovieTvFile& file, const std::string& codec,
                                                    const std::atomic<bool>& cancel) {
    Budget one;
    return open(file, codec, cancel, one);
  }
  // For an independent provider's bounded UTF-8 download. No server
  // credentials or provider filename enter the player.
  static constexpr size_t textLimit = 4u << 20;
  static std::shared_ptr<const MovieTvSubtitle> fromText(const std::string& text, const std::string& codec,
                                                        const std::atomic<bool>& cancel);
  ~MovieTvSubtitle();
  MovieTvSubtitle(const MovieTvSubtitle&) = delete;
  const std::string& path() const { return path_; }

 private:
  MovieTvSubtitle() = default;
  static std::shared_ptr<MovieTvSubtitle> create();
  int fd_ = -1;
  std::string path_;
};
