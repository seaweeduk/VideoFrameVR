// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "direct_pipelines.h"
#include "flat_screen.h"

#include <optional>

class Pipelines;

// Level zero stays in the decoder. Both eyes and subsequent headset frames
// share one pyramid starting at level one. Only a new picture (including a
// change to the colour conversion on pause) needs another reduction. Black
// bars the screen hides (ShownPart) are reduced once, with the first
// picture that has them hidden so: the next ones only draw the shown part,
// and the bars stay as that picture left them.
class DirectMipmaps {
 public:
  ~DirectMipmaps();
  bool init(GpuContext& gpu, DirectVideo& direct, Pipelines& scene);
  bool record(const GpuContext::FrameSlot& slot, const DirectFrame& frame, const ShownPart& shown);
  void release();
  void abandoned() {
    cached_.reset();
    part_ = {};
  }
  VkDescriptorSet set() const { return set_; }
  unsigned tp10Set() const { return tp10Set_; }

 private:
  struct Conversion {
    float range[4], matrix[4];
    uint32_t flags;
    float kneeSignal, peakSignal, peakLight;
  };
  struct Picture {
    uint64_t serial;
    Conversion conversion;
  };
  // The part of the first level that holds what the screen shows.
  struct Part {
    uint32_t x = 0, y = 0, width = 0, height = 0;
    bool operator==(const Part& o) const {
      return x == o.x && y == o.y && width == o.width && height == o.height;
    }
  };
  bool resize(uint32_t width, uint32_t height);
  Part shownPart(const ShownPart& shown) const;

  GpuContext* gpu_ = nullptr;
  DirectVideo* direct_ = nullptr;
  Pipelines* scene_ = nullptr;
  DirectPipelines pipelines_;
  // pass_ draws the whole level, keepPass_ a part of it and keeps the rest.
  VkRenderPass pass_ = VK_NULL_HANDLE, keepPass_ = VK_NULL_HANDLE;
  GpuImage image_;
  VkImageView first_ = VK_NULL_HANDLE;
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  unsigned tp10Set_ = DirectVideo::kNoExtra;
  std::optional<Picture> cached_;
  // Of the last whole build, still in the image (none: width 0), and its
  // Conversion::range.
  Part part_;
  float keptRange_[4] = {};
};
