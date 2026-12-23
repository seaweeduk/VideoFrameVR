// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "direct_video.h"
#include "gpu_context.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>

// The pipelines that sample a decoded frame mpv handed out (DirectFrame),
// for work outside the eye passes (DirectDepth, BarsProbe): one fragment
// shader in its builds for each kind of frame, its two planes, a Q10C
// frame's TP10 descriptors, a Q08C frame's one image per chroma siting, and
// optionally the HDR builds of the first two. Each drawn over one pass's
// attachment (fullscreenPipeline), with its push constants in the fragment
// stage. Main thread.
class DirectPipelines {
 public:
  struct Spirv {
    const uint32_t* code = nullptr;  // nullptr: no such build
    size_t bytes = 0;
  };
  struct Builds {
    Spirv planes, tp10, ycbcr;
    // HDR frames' (planes and TP10). Without them HDR frames take the
    // others' pipelines.
    Spirv hdr, tp10Hdr;
    Spirv tp10Thumbnail;  // optional, same layout as tp10
    Spirv q08cFocus;      // optional, same layouts as ycbcr
  };
  // Which optional pipelines could not be made, where direct takes such frames.
  struct Missing {
    bool tp10 = false, q08c = false, hdr = false;
  };

  DirectPipelines() = default;
  DirectPipelines(const DirectPipelines&) = delete;
  DirectPipelines& operator=(const DirectPipelines&) = delete;
  ~DirectPipelines();

  // False if the planes' sampler, set layout, layout or pipeline could not
  // be made; the others are optional (`missing`). `layoutName` and
  // `pipelineName` label their objects.
  bool init(GpuContext& gpu, DirectVideo& direct, VkRenderPass pass, uint32_t pushBytes,
            VkColorComponentFlags writeMask, const Builds& builds, const char* layoutName,
            const char* pipelineName, Missing& missing);

  // frame's, or VK_NULL_HANDLE if it was not made.
  VkPipeline pipeline(const DirectFrame& frame) const;
  VkPipeline tp10Thumbnail() const { return tp10Thumbnail_; }
  VkPipeline q08cFocus(int siting) const { return q08cFocus_[siting]; }
  VkPipelineLayout layout(const DirectFrame& frame) const;
  // A pipeline for frame was made.
  bool usable(const DirectFrame& frame) const {
    return (frame.q08c() < 0 || q08cPipeline_[frame.q08c()]) && pipeline(frame);
  }
  // Binds frame's planes, descriptors or image as set 0 of layout(frame).
  void bind(VkCommandBuffer cmd, const DirectFrame& frame) const;

 private:
  GpuContext* gpu_ = nullptr;
  DirectVideo* direct_ = nullptr;
  bool hdrBuilds_ = false;
  VkSampler sampler_ = VK_NULL_HANDLE;              // the planes'
  VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;  // the planes, pushed per draw
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkPipelineLayout tp10Layout_ = VK_NULL_HANDLE;  // Q10C frames (VK_NULL_HANDLE without)
  VkPipeline tp10Pipeline_ = VK_NULL_HANDLE;
  VkPipeline tp10Thumbnail_ = VK_NULL_HANDLE;
  // HDR frames, planes and Q10C (VK_NULL_HANDLE without).
  VkPipeline hdrPipeline_ = VK_NULL_HANDLE;
  VkPipeline tp10HdrPipeline_ = VK_NULL_HANDLE;
  // Q08C frames, for each chroma siting (VK_NULL_HANDLE without).
  VkPipelineLayout q08cLayout_[kQ08cSitings] = {};
  VkPipeline q08cPipeline_[kQ08cSitings] = {};
  VkPipeline q08cFocus_[kQ08cSitings] = {};
};
