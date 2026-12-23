// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <memory>
#include <mutex>
#include <thread>
#include <utility>

// A value worked out on a detached thread, taken once it is there. A newer
// start() drops an unfinished one, which is never waited for.
template <typename T>
class Async {
 public:
  template <typename Work>
  void start(Work work) {
    auto box = std::make_shared<Box>();
    box_ = box;
    std::thread([box, work = std::move(work)]() mutable {
      T value = work();
      std::lock_guard<std::mutex> lock(box->mutex);
      box->value = std::move(value);
      box->done = true;
    }).detach();
  }
  // Once it is done, its value (once).
  bool take(T& value) {
    if (!box_) return false;
    {
      std::lock_guard<std::mutex> lock(box_->mutex);
      if (!box_->done) return false;
      value = std::move(box_->value);
    }
    box_.reset();
    return true;
  }
  bool running() const { return bool(box_); }

 private:
  struct Box {
    std::mutex mutex;
    bool done = false;
    T value;
  };
  std::shared_ptr<Box> box_;
};
