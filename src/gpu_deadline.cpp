// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "gpu_deadline.h"

#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

// SYNC_IOC_SET_DEADLINE (Linux 6.4), newer than the build SDK's headers.
struct SetDeadline {
  uint64_t deadlineNs;
  uint64_t pad;
};
constexpr unsigned long kSetDeadline = _IOW('>', 5, SetDeadline);
constexpr auto kHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;

}  // namespace

GpuDeadline::GpuDeadline(VkPhysicalDevice physical, VkDevice device, PFN_vkGetSemaphoreFdKHR exportFd)
    : device_(device), exportFd_(exportFd) {
  VkPhysicalDeviceExternalSemaphoreInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
  external.handleType = kHandle;
  VkExternalSemaphoreProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
  vkGetPhysicalDeviceExternalSemaphoreProperties(physical, &external, &properties);
  if (!(properties.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)) return;
  VkExportSemaphoreCreateInfo exported{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
  exported.handleTypes = kHandle;
  VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  info.pNext = &exported;
  for (int i = 0; i < 4; ++i) {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    if (vkCreateSemaphore(device_, &info, nullptr, &semaphore) != VK_SUCCESS) break;
    all_.push_back(semaphore);
  }
  if (all_.empty()) return;
  free_ = all_;
  clock_ = open("/sys/class/devfreq/3d00000.gpu/cur_freq", O_RDONLY | O_CLOEXEC);
  worker_ = std::thread([this] { work(); });
}

GpuDeadline::~GpuDeadline() {
  if (worker_.joinable()) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    wake_.notify_one();
    worker_.join();
  }
  if (clock_ >= 0) close(clock_);
  for (auto semaphore : all_) vkDestroySemaphore(device_, semaphore, nullptr);
}

VkSemaphore GpuDeadline::take(Timing timing) {
  if (timing == Timing::None || all_.empty()) return VK_NULL_HANDLE;
  // An immediate hint would boost every late draw. Only the 422 MHz step
  // consistently ran too slowly, even compared with lower requested clocks.
  if (timing == Timing::AfterWait) {
    char text[32]{};
    if (clock_ < 0 || pread(clock_, text, sizeof text - 1, 0) <= 0 ||
        std::strtol(text, nullptr, 10) != 422000000)
      return VK_NULL_HANDLE;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (free_.empty()) return VK_NULL_HANDLE;
  const auto signal = free_.back();
  free_.pop_back();
  return signal;
}

void GpuDeadline::give(VkSemaphore signal, Timing timing) {
  // The GPU can slow down after submission. Arm every ahead draw; the
  // driver only asks for a boost if work remains 3 ms before the deadline.
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  const uint64_t ns = now.tv_sec * 1000000000ull + now.tv_nsec;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    jobs_.push_back({signal, ns + (timing == Timing::Ahead ? 12000000 : 0)});
  }
  wake_.notify_one();
}

void GpuDeadline::work() {
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
    if (stop_ && jobs_.empty()) return;
    const Job job = jobs_.front();
    jobs_.pop_front();
    lock.unlock();
    VkSemaphoreGetFdInfoKHR get{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    get.semaphore = job.signal;
    get.handleType = kHandle;
    int fd = -1;
    const bool exported = exportFd_(device_, &get, &fd) == VK_SUCCESS;
    bool supported = true;
    if (exported && fd >= 0) {
      SetDeadline deadline{job.deadlineNs, 0};
      supported = ioctl(fd, kSetDeadline, &deadline) == 0;
      close(fd);
    }
    lock.lock();
    // Only a successful sync_fd export consumes the pending signal. Retire
    // the semaphore on error so unsupported kernels stop getting hints.
    if (exported && supported) free_.push_back(job.signal);
  }
}
