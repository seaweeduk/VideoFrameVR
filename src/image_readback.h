// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// A small square level of an image copied back to the CPU without waiting
// for it: the frame that changes the image records a copy into its frame
// slot's buffer, and collect() reads the newest copy the GPU has finished,
// a frame or more later. Used for the picture's colours (RoomColour), by
// ScreenLight and PictureGlow.
class ImageReadback {
 public:
  // The newest copy read: RGBA8 texels (BGRA if bgr), rows top first.
  // serial: which copy, 0 none yet.
  struct Pixels {
    uint64_t serial = 0;
    const uint8_t* pixels = nullptr;
    size_t stride = 0;
    bool bgr = false;
  };

  ~ImageReadback();
  // A buffer per frame slot for `size` x `size` texels of `format` (four
  // bytes each).
  bool create(GpuContext& gpu, uint32_t size, VkFormat format, const char* what);
  // Use a smaller square at the origin, or return to the allocated size.
  // No copy of the old size is returned after a change.
  void setSize(uint32_t size);
  uint32_t size() const { return size_; }
  // Records the copy of one level of `image` into the slot's buffer:
  // after its writes as a colour attachment, in SHADER_READ_ONLY_OPTIMAL
  // before and after.
  void copy(const GpuContext::FrameSlot& slot, VkImage image, uint32_t level = 0);
  // Reads the newest copy the GPU has finished, if it is newer than the
  // last one read (never waits).
  void collect();
  const Pixels& pixels() const { return pixels_; }
  // The copies made so far are of something no longer shown: none of them
  // is read from now on, and there are no pixels until a newer one is.
  void discard();
  // What became of the frame recorded last; `value`: its submission's on
  // the frame timeline.
  void submitted(uint64_t value);
  void abandoned();

 private:
  // A frame slot's copy: none, in the frame being recorded, on the GPU
  // until the slot comes back.
  enum class Copy { None, Recording, Pending };

  GpuContext* gpu_ = nullptr;
  uint32_t size_ = 0;
  GpuBuffer buffers_[GpuContext::kFramesInFlight];
  Copy copy_[GpuContext::kFramesInFlight] = {};
  uint64_t copied_[GpuContext::kFramesInFlight] = {};  // a pending copy's submission
  std::vector<uint8_t> bytes_;
  Pixels pixels_;
};
