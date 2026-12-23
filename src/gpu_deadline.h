// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <vulkan/vulkan.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

// Export a submission's completion fence on a worker. The export may wait
// for the Vulkan driver's submit thread, but drawing the next frame must not.
class GpuDeadline {
 public:
  enum class Timing { None, Ahead, AfterWait };
  GpuDeadline(VkPhysicalDevice physical, VkDevice device, PFN_vkGetSemaphoreFdKHR exportFd);
  ~GpuDeadline();

  // Optional extra signal. No semaphore available means no hint this frame.
  VkSemaphore take(Timing timing);
  void give(VkSemaphore signal, Timing timing);

 private:
  struct Job {
    VkSemaphore signal;
    uint64_t deadlineNs;
  };
  void work();
  VkDevice device_;
  PFN_vkGetSemaphoreFdKHR exportFd_;
  int clock_ = -1;
  std::vector<VkSemaphore> all_, free_;
  std::deque<Job> jobs_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
  std::thread worker_;
};
