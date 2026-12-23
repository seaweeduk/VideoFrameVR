// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "direct_pipelines.h"

#include "offscreen_pass.h"

#include <iterator>
#include <vector>

DirectPipelines::~DirectPipelines() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  VkSampler sampler = sampler_;
  VkDescriptorSetLayout setLayout = setLayout_;
  std::vector<VkPipelineLayout> layouts{layout_, tp10Layout_};
  std::vector<VkPipeline> pipelines{pipeline_, tp10Pipeline_, tp10Thumbnail_, hdrPipeline_,
                                    tp10HdrPipeline_};
  layouts.insert(layouts.end(), std::begin(q08cLayout_), std::end(q08cLayout_));
  pipelines.insert(pipelines.end(), std::begin(q08cPipeline_), std::end(q08cPipeline_));
  pipelines.insert(pipelines.end(), std::begin(q08cFocus_), std::end(q08cFocus_));
  gpu_->retire([d, sampler, setLayout, layouts, pipelines] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkPipelineLayout l : layouts)
      if (l) vkDestroyPipelineLayout(d, l, nullptr);
    if (setLayout) vkDestroyDescriptorSetLayout(d, setLayout, nullptr);
    if (sampler) vkDestroySampler(d, sampler, nullptr);
  });
}

bool DirectPipelines::init(GpuContext& gpu, DirectVideo& direct, VkRenderPass pass,
                           uint32_t pushBytes, VkColorComponentFlags writeMask,
                           const Builds& builds, const char* layoutName,
                           const char* pipelineName, Missing& missing) {
  gpu_ = &gpu;
  direct_ = &direct;
  hdrBuilds_ = builds.hdr.code != nullptr;
  VkDevice d = gpu.device();
  // The planes as the eye passes sample them, pushed per draw (the shader
  // takes several taps).
  if (!direct.createPlanesLayout(sampler_, setLayout_)) return false;
  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, pushBytes};
  auto makeLayout = [&](VkDescriptorSetLayout set, VkPipelineLayout& layout) {
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &set;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    return gpu.check(vkCreatePipelineLayout(d, &layoutInfo, nullptr, &layout), layoutName);
  };
  auto make = [&](VkPipelineLayout layout, const Spirv& spirv, VkPipelineCreateFlags flags) {
    return fullscreenPipeline(gpu, layout, pass, spirv.code, spirv.bytes, flags, writeMask,
                              pipelineName);
  };
  if (!makeLayout(setLayout_, layout_)) return false;
  pipeline_ = make(layout_, builds.planes, 0);
  if (!pipeline_) return false;
  if (direct.acceptsQ10c()) {
    if (makeLayout(direct.tp10SetLayout(), tp10Layout_))
      tp10Pipeline_ = make(tp10Layout_, builds.tp10, VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT);
    missing.tp10 = !tp10Pipeline_;
    if (tp10Pipeline_ && builds.tp10Thumbnail.code)
      tp10Thumbnail_ =
          make(tp10Layout_, builds.tp10Thumbnail, VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT);
  }
  if (direct.acceptsQ08c()) {
    bool all = true;
    for (int s = 0; s < kQ08cSitings; ++s) {
      if (makeLayout(direct.q08cSetLayouts()[s], q08cLayout_[s]))
        q08cPipeline_[s] = make(q08cLayout_[s], builds.ycbcr, 0);
      if (q08cPipeline_[s] && builds.q08cFocus.code)
        q08cFocus_[s] = make(q08cLayout_[s], builds.q08cFocus, 0);
      all = all && q08cPipeline_[s];
    }
    missing.q08c = !all;
  }
  if (hdrBuilds_ && direct.acceptsHdr()) {
    // HDR frames are always 10-bit: no Q08C one.
    hdrPipeline_ = make(layout_, builds.hdr, 0);
    if (tp10Layout_)
      tp10HdrPipeline_ = make(tp10Layout_, builds.tp10Hdr, VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT);
    missing.hdr = !hdrPipeline_ || (tp10Layout_ && !tp10HdrPipeline_);
  }
  return true;
}

VkPipeline DirectPipelines::pipeline(const DirectFrame& frame) const {
  const int q08c = frame.q08c();
  if (hdrBuilds_ && frame.hdr()) return frame.tp10() ? tp10HdrPipeline_ : hdrPipeline_;
  return frame.tp10() ? tp10Pipeline_ : q08c >= 0 ? q08cPipeline_[q08c] : pipeline_;
}

VkPipelineLayout DirectPipelines::layout(const DirectFrame& frame) const {
  const int q08c = frame.q08c();
  return frame.tp10() ? tp10Layout_ : q08c >= 0 ? q08cLayout_[q08c] : layout_;
}

void DirectPipelines::bind(VkCommandBuffer cmd, const DirectFrame& frame) const {
  direct_->bindFrame(cmd, layout(frame), frame, sampler_);
}
