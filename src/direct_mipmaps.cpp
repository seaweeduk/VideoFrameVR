// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "direct_mipmaps.h"

#include "hdr_peak.h"
#include "offscreen_pass.h"
#include "pipelines.h"
#include "scene_geometry.h"
#include "shaders/direct_mip.frag.h"
#include "shaders/direct_mip_hdr.frag.h"
#include "shaders/direct_mip_tp10.frag.h"
#include "shaders/direct_mip_tp10_hdr.frag.h"
#include "shaders/direct_mip_ycbcr.frag.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace {
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_SRGB;
}

DirectMipmaps::~DirectMipmaps() {
  if (!gpu_) return;
  release();
  gpu_->retire([d = gpu_->device(), p = pass_, k = keepPass_] {
    if (p) vkDestroyRenderPass(d, p, nullptr);
    if (k) vkDestroyRenderPass(d, k, nullptr);
  });
}

void DirectMipmaps::release() {
  cached_.reset();
  part_ = {};
  set_ = VK_NULL_HANDLE;
  VkFramebuffer fb = std::exchange(framebuffer_, VK_NULL_HANDLE);
  VkImageView view = std::exchange(first_, VK_NULL_HANDLE);
  VkDescriptorPool pool = std::exchange(pool_, VK_NULL_HANDLE);
  if (fb || view || pool)
    gpu_->retire([d = gpu_->device(), fb, view, pool] {
      if (pool) vkDestroyDescriptorPool(d, pool, nullptr);
      if (fb) vkDestroyFramebuffer(d, fb, nullptr);
      if (view) vkDestroyImageView(d, view, nullptr);
    });
  gpu_->retire(image_);
}

bool DirectMipmaps::init(GpuContext& gpu, DirectVideo& direct, Pipelines& scene) {
  gpu_ = &gpu;
  direct_ = &direct;
  scene_ = &scene;
  constexpr auto stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  constexpr auto reads = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
  // recordMipmaps leaves the levels for the eye shaders to read.
  if (!createOffscreenPass(gpu, kFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           stages, stages, reads, pass_, "direct mipmap pass") ||
      !createOffscreenPass(gpu, kFormat, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stages, stages, reads, keepPass_,
                           "direct mipmap pass (shown part)"))
    return false;
  DirectPipelines::Builds builds;
  builds.planes = {kSpirv_direct_mip_frag, sizeof(kSpirv_direct_mip_frag)};
  builds.tp10 = {kSpirv_direct_mip_tp10_frag, sizeof(kSpirv_direct_mip_tp10_frag)};
  builds.ycbcr = {kSpirv_direct_mip_ycbcr_frag, sizeof(kSpirv_direct_mip_ycbcr_frag)};
  builds.hdr = {kSpirv_direct_mip_hdr_frag, sizeof(kSpirv_direct_mip_hdr_frag)};
  builds.tp10Hdr = {kSpirv_direct_mip_tp10_hdr_frag, sizeof(kSpirv_direct_mip_tp10_hdr_frag)};
  DirectPipelines::Missing missing;
  static_assert(sizeof(Conversion) == 48, "direct_mip.frag push constants");
  constexpr auto rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  return pipelines_.init(gpu, direct, pass_, sizeof(Conversion), rgba, builds, "direct mipmap layout",
                         "direct mipmap pipeline", missing) &&
         !missing.tp10 && !missing.q08c && !missing.hdr &&
         scene.initMipmaps(direct.acceptsQ10c(), direct.acceptsQ08c(), direct.acceptsHdr());
}

bool DirectMipmaps::resize(uint32_t width, uint32_t height) {
  if (width == image_.width && height == image_.height && set_) return true;
  release();
  VkDevice d = gpu_->device();
  uint32_t levels = 1;
  for (uint32_t n = std::max(width, height); n > 1; n >>= 1) ++levels;
  constexpr auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!gpu_->createImage(width, height, levels, kFormat, usage, image_, "direct mipmaps")) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = image_.image;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = kFormat;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (!gpu_->check(vkCreateImageView(d, &view, nullptr, &first_), "first video mip") ||
      !createOffscreenFramebuffer(*gpu_, pass_, first_, width, height, framebuffer_, "video mip target"))
    return false;

  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  if (!gpu_->check(vkCreateDescriptorPool(d, &pool, nullptr, &pool_), "video mip pool")) return false;
  const VkDescriptorSetLayout layout = scene_->keyMaskSetLayout();
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = pool_;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &layout;
  if (!gpu_->check(vkAllocateDescriptorSets(d, &alloc, &set_), "video mip set")) return false;
  const VkDescriptorImageInfo image{scene_->sampler(Pipelines::kVideoTrilinear), image_.view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = set_;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
  std::printf("Video: direct mipmaps, %u levels from %ux%u\n", levels, width, height);
  return true;
}

// Four rows and columns more than the screen shows: the taps at its edge,
// and the six rows of the frame next to the picture that BarsProbe leaves
// unwatched (bars_follow.h).
DirectMipmaps::Part DirectMipmaps::shownPart(const ShownPart& shown) const {
  constexpr uint32_t kMargin = 4;
  auto span = [](float hidden, uint32_t size, uint32_t& first, uint32_t& count) {
    const float h = std::clamp(hidden, 0.0f, 0.5f);
    const auto lo = static_cast<uint32_t>(std::floor(h * size));
    const auto hi = static_cast<uint32_t>(std::ceil((1.0f - h) * size));
    first = lo > kMargin ? lo - kMargin : 0;
    count = std::max(std::min(hi + kMargin, size), first + 1) - first;
  };
  Part part;
  span(shown.hiddenX, image_.width, part.x, part.width);
  span(shown.hiddenY, image_.height, part.y, part.height);
  return part;
}

bool DirectMipmaps::record(const GpuContext::FrameSlot& slot, const DirectFrame& frame,
                           const ShownPart& shown) {
  const Texture& t = frame.texture();
  if (!resize(t.width / 2, t.height / 2)) {
    release();
    direct_->setDirectMipmaps(false);
    return false;
  }
  if (frame.tp10()) {
    tp10Set_ = DirectVideo::mipSet(slot.index);
    direct_->setTp10Extra(tp10Set_, image_.view, scene_->sampler(Pipelines::kVideoTrilinear));
  }
  const YuvColor& color = frame.color();
  Conversion c{};
  std::copy_n(color.range, 4, c.range);
  std::copy_n(color.matrix, 4, c.matrix);
  if (color.tvGamma) c.flags |= kTvGamma;
  if (color.hlg) c.flags |= kHlg;
  if (frame.hdr() && c.matrix[0] > 0) {
    // The same BT.2390 knee for every texel (hdrKnee in hdr.glsl).
    const double knee = pqSignal(c.matrix[0]), peak = 3 * pqSignal(1.0) - 2 * knee;
    c.kneeSignal = static_cast<float>(knee);
    c.peakSignal = static_cast<float>(peak);
    c.peakLight = static_cast<float>(pqLight(peak));
  }
  const Part part = shownPart(shown);
  if (cached_ && cached_->serial == frame.serial() && part == part_ &&
      std::memcmp(&cached_->conversion, &c, sizeof(c)) == 0)
    return true;

  VkCommandBuffer cmd = slot.cmd;
  const VkRect2D whole{{0, 0}, {image_.width, image_.height}};
  // The hidden part is in the image as the last whole build drew it while
  // the shown part stays the same: PictureBars shows the whole frame again
  // as soon as something appears in a bar.
  // Black is another colour after a change of brightness or contrast.
  const bool keep = part == part_ && std::equal(c.range, c.range + 4, keptRange_) &&
                    (part.width < image_.width || part.height < image_.height);
  const VkRect2D area = keep ? VkRect2D{{static_cast<int32_t>(part.x), static_cast<int32_t>(part.y)},
                                        {part.width, part.height}}
                             : whole;
  part_ = part;
  std::copy_n(c.range, 4, keptRange_);
  beginOffscreenPass(cmd, keep ? keepPass_ : pass_, framebuffer_, area, false);
  setViewport(cmd, whole);
  vkCmdSetScissor(cmd, 0, 1, &area);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.pipeline(frame));
  pipelines_.bind(cmd, frame);
  vkCmdPushConstants(cmd, pipelines_.layout(frame), VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(c), &c);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
  recordMipmaps(cmd, image_.image, image_.width, image_.height, image_.levels,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
  cached_ = Picture{frame.serial(), c};
  return true;
}
