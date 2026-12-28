// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "eye_targets.h"

#include "foveation.h"
#include "platform.h"
#include "xr_context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

constexpr VkFormat kDepth = VK_FORMAT_D16_UNORM;
constexpr VkImageLayout kRateLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
constexpr VkPipelineStageFlags kReadRates = VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
constexpr VkImageSubresourceLayers kColorLayer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

VkImageMemoryBarrier transition(VkImage image, VkImageLayout from, VkImageLayout to,
                                VkAccessFlags src, VkAccessFlags dst) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = src;
  barrier.dstAccessMask = dst;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return barrier;
}

// Centre on a texel boundary. Each byte encodes log2(width) << 2 | log2(height).
void fillPattern(uint8_t* pixels, int width, int height, const Foveation& fov, const TileGrid& grid) {
  const auto sharp = fov.sharpSize(0);
  const int rx = sharp.width / 16, ry = sharp.height / 16;
  const int outerX = rx + grid.binWidth / 8, outerY = ry + grid.binHeight / 8;
  for (int y = 0; y < height; ++y) {
    uint8_t* row = pixels + y * width;
    const float dy = std::abs((y + 0.5f) - height / 2);
    auto band = [&](int span, int value) {
      const int radius = std::min(span, width / 2);
      std::memset(row + width / 2 - radius, value, 2 * radius);
    };
    std::memset(row, fov.outsideRate() == 4 ? 10 : 5, width);
    if (fov.hasRing() && dy < outerY) band(outerX, 5);
    if (dy < ry) band(rx, 0);
  }
}

}  // namespace

EyeTargets::~EyeTargets() {
  if (!gpu_) return;
  retireFramebuffers();
  gpu_->retire(pattern_);
  gpu_->retire(depth_);
  VkDevice d = gpu_->device();
  const VkRenderPass passes[] = {sets_[0].main, sets_[0].plain, sets_[1].main, sets_[1].plain, surround_, smoothPass_};
  gpu_->retire([d, passes] {
    for (VkRenderPass pass : passes)
      if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
}

VkFormat EyeTargets::format() const { return xr_->eyeFormat(); }

void EyeTargets::retireFramebuffers() {
  retireSmooth();
  std::vector<VkFramebuffer> framebuffers;
  for (Set& set : sets_) {
    for (auto* images : {set.framebuffers, set.plainFramebuffers}) {
      for (int eye = 0; eye < 2; ++eye) {
        framebuffers.insert(framebuffers.end(), images[eye].begin(), images[eye].end());
        images[eye].clear();
      }
    }
  }
  VkDevice d = gpu_->device();
  gpu_->retire([d, framebuffers] {
    for (VkFramebuffer f : framebuffers) vkDestroyFramebuffer(d, f, nullptr);
  });
  for (auto& eye : rates_) {
    for (auto& rate : eye) gpu_->retire(rate.image);
    eye.clear();
  }
  depthState_ = Images::Unused;
}

VkRenderPass EyeTargets::createPass(GpuContext& gpu, VkFormat format, bool density, Background background) {
  const bool smooth = background == Background::Smooth;
  const bool depth = smooth || background == Background::Mesh;
  const bool rate = density && gpu.caps().attachmentRate;
  VkAttachmentDescription2 attachments[3] = {{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2},
                                             {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2},
                                             {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2}};
  VkAttachmentDescription2& color = attachments[0];
  color.format = format;
  color.samples = smooth ? kRoomSamples : VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = background == Background::Surround ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                                    : VK_ATTACHMENT_LOAD_OP_CLEAR;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  // What OpenXR expects the image in when it is released.
  color.finalLayout = smooth ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  // The rasterizer reads one of two mutually exclusive map formats.
  const uint32_t mapIndex = depth ? 2 : 1;
  VkAttachmentDescription2& map = attachments[mapIndex];
  map.format = rate ? VK_FORMAT_R8_UINT : VK_FORMAT_R8G8_UNORM;
  map.samples = VK_SAMPLE_COUNT_1_BIT;
  map.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  map.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  map.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  map.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  map.initialLayout = rate ? kRateLayout : VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
  map.finalLayout = map.initialLayout;

  VkAttachmentReference2 colorRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  colorRef.attachment = 0;
  colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colorRef.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colorRef;
  VkAttachmentReference2 depthRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  if (depth) {
    attachments[1] = color;
    attachments[1].format = kDepth;
    depthRef.attachment = 1;
    depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (!smooth) {
      attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      attachments[1].finalLayout = depthRef.layout;
    }
    depthRef.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    subpass.pDepthStencilAttachment = &depthRef;
  }

  // In: colour writes wait for the runtime's last use of the image (its
  // semaphore wait on the queue covers it at this stage). Out: the writes
  // are made available for the compositor's copy after release.
  VkSubpassDependency2 deps[2] = {{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2},
                                  {VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2}};
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].srcAccessMask = 0;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
  if (density && !rate) {
    deps[0].dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_DENSITY_PROCESS_BIT_EXT;
    deps[0].dstAccessMask |= VK_ACCESS_FRAGMENT_DENSITY_MAP_READ_BIT_EXT;
  }
  if (depth) {
    // The previous eye (possibly the previous frame) used the same image.
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcStageMask |= tests;
    deps[0].dstStageMask |= tests;
    deps[0].srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  }
  deps[1].srcSubpass = 0;
  deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
  deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].dstAccessMask = 0;
  if (smooth) {
    // The eye's pass reads both images before the next eye clears them.
    deps[0].srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcStageMask = deps[0].dstStageMask;
    deps[1].srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  }

  VkRenderPassFragmentDensityMapCreateInfoEXT densityInfo{
      VK_STRUCTURE_TYPE_RENDER_PASS_FRAGMENT_DENSITY_MAP_CREATE_INFO_EXT};
  densityInfo.fragmentDensityMapAttachment = {mapIndex, VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT};
  VkRenderPassCreateInfo2 info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
  VkAttachmentReference2 rateRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, mapIndex,
                                 kRateLayout, VK_IMAGE_ASPECT_COLOR_BIT};
  VkFragmentShadingRateAttachmentInfoKHR rateInfo{
      VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR, nullptr, &rateRef, {8, 8}};
  if (rate) subpass.pNext = &rateInfo;
  else if (density) info.pNext = &densityInfo;
  info.attachmentCount = mapIndex + density;
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  info.dependencyCount = 2;
  info.pDependencies = deps;
  VkRenderPass pass = VK_NULL_HANDLE;
  return gpu.check(vkCreateRenderPass2(gpu.device(), &info, nullptr, &pass), "eye render pass")
             ? pass : VK_NULL_HANDLE;
}

bool EyeTargets::init(GpuContext& gpu, const XrContext& xr) {
  gpu_ = &gpu;
  xr_ = &xr;
  foveated_ = xr.foveated();
  for (bool depth : {false, true}) {
    Set& set = sets_[depth];
    const Background background = depth ? Background::Mesh : Background::Clear;
    set.main = createPass(gpu, xr.eyeFormat(), foveated_, background);
    if (!set.main) return false;
    if (foveated_) {
      set.plain = createPass(gpu, xr.eyeFormat(), false, background);
      if (!set.plain) return false;
    }
  }
  // Only loadOp differs, so the same framebuffers and pipelines work.
  if (foveated_) surround_ = createPass(gpu, xr.eyeFormat(), true, Background::Surround);
  if (!kStandaloneHeadset && !foveated_) {
    smoothPass_ = createPass(gpu, xr.eyeFormat(), false, Background::Smooth);
    if (!smoothPass_) return false;
  }
  return makeFramebuffers(false);
}

bool EyeTargets::prepareDepth() {
  if (depthState_ != Images::Unused) return depthState_ == Images::Ready;
  depthState_ = Images::Failed;
  int width = 0, height = 0;
  for (int eye = 0; eye < xr_->eyeCount() && eye < 2; ++eye) {
    width = std::max(width, xr_->eyeWidth(eye));
    height = std::max(height, xr_->eyeHeight(eye));
  }
  // Every attachment in a pass with a moving density map needs the offset bit.
  const VkImageCreateFlags flags = foveated_ && !gpu_->caps().attachmentRate
                                      ? VK_IMAGE_CREATE_FRAGMENT_DENSITY_MAP_OFFSET_BIT_QCOM : 0;
  const VkImageUsageFlags usage =
      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
  if (depth_.width != uint32_t(width) || depth_.height != uint32_t(height)) {
    gpu_->retire(depth_);
    if (!gpu_->createImage(width, height, 1, kDepth, usage, depth_, "room depth", VK_SAMPLE_COUNT_1_BIT, flags))
      return false;
  }
  if (!makeFramebuffers(true)) return false;
  depthState_ = Images::Ready;
  return true;
}

bool EyeTargets::prepareSmooth(bool wanted) {
  if (!wanted || !smoothPass_ || depthState_ != Images::Ready) {
    retireSmooth();
    return false;
  }
  if (smoothState_ != Images::Unused) return smoothState_ == Images::Ready;
  smoothState_ = Images::Ready;
  VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fb.renderPass = smoothPass_;
  fb.width = depth_.width;
  fb.height = depth_.height;
  fb.layers = 1;
  auto image = [&](VkFormat format, VkImageUsageFlags attachment, GpuImage& out) {
    return gpu_->createImage(fb.width, fb.height, 1, format, attachment | VK_IMAGE_USAGE_SAMPLED_BIT, out,
                             "smooth room", kRoomSamples);
  };
  if (image(format(), VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, smoothColour_) &&
      image(kDepth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, smoothDepth_)) {
    const VkImageView views[] = {smoothColour_.view, smoothDepth_.view};
    fb.attachmentCount = 2;
    fb.pAttachments = views;
    if (gpu_->check(vkCreateFramebuffer(gpu_->device(), &fb, nullptr, &smoothFramebuffer_), "smooth room"))
      return true;
  }
  retireSmooth();
  smoothState_ = Images::Failed;  // until it's switched off and on, or the eyes' size changes
  return false;
}

void EyeTargets::retireSmooth() {
  if (smoothState_ == Images::Unused) return;
  smoothState_ = Images::Unused;
  gpu_->retire([d = gpu_->device(), fb = smoothFramebuffer_] { vkDestroyFramebuffer(d, fb, nullptr); });
  smoothFramebuffer_ = VK_NULL_HANDLE;
  gpu_->retire(smoothColour_);
  gpu_->retire(smoothDepth_);
}

// At the size in use, not the images' (a rectangle at their origin): Turnip
// bins a pass by its framebuffer's size, so the bins are those of an image of
// that size (docs/vulkan-renderer.md, 5.5).
bool EyeTargets::makeFramebuffers(bool depth) {
  const XrContext& xr = *xr_;
  version_ = xr.eyeTargetsVersion();
  auto make = [&](VkRenderPass pass, bool density, std::vector<VkFramebuffer>* out) {
    for (int eye = 0; eye < xr.eyeCount() && eye < 2; ++eye) {
      const std::vector<VkImageView>& views = xr.eyeViews(eye);
      const bool rate = density && gpu_->caps().attachmentRate;
      if (density && !rate && xr.densityMapViews(eye).size() < views.size()) continue;
      if (rate && !depth) {
        rates_[eye].resize(views.size());
        for (auto& map : rates_[eye]) {
          if (!gpu_->createImage((xr.eyeWidth(eye) + 7) / 8, (xr.eyeHeight(eye) + 7) / 8,
                                 1, VK_FORMAT_R8_UINT, VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                 VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR,
                                 map.image, "shading rate attachment")) return false;
        }
      }
      for (size_t i = 0; i < views.size(); ++i) {
        VkImageView attachments[3] = {views[i]};
        uint32_t count = 1;
        if (depth) attachments[count++] = depth_.view;
        if (rate) attachments[count++] = rates_[eye][i].image.view;
        else if (density) attachments[count++] = xr.densityMapViews(eye)[i];
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = pass;
        fb.attachmentCount = count;
        fb.pAttachments = attachments;
        fb.width = static_cast<uint32_t>(xr.eyeWidth(eye));
        fb.height = static_cast<uint32_t>(xr.eyeHeight(eye));
        fb.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        if (!gpu_->check(vkCreateFramebuffer(gpu_->device(), &fb, nullptr, &framebuffer),
                         "eye framebuffer"))
          return false;
        out[eye].push_back(framebuffer);
      }
    }
    return true;
  };
  Set& set = sets_[depth];
  return make(set.main, foveated_, set.framebuffers) &&
         (!set.plain || make(set.plain, false, set.plainFramebuffers));
}

bool EyeTargets::update(const Foveation& foveation, bool depth) {
  if (version_ != xr_->eyeTargetsVersion()) {
    retireFramebuffers();
    if (!makeFramebuffers(false)) return false;
  }
  if (gpu_->caps().attachmentRate && !prepareRates(foveation)) return false;
  if (depth) prepareDepth();  // fall back to colour only on allocation failure
  return true;
}

bool EyeTargets::prepareRates(const Foveation& fov) {
  if (fov.level() == FoveationLevel::Off || patternVersion_ == fov.mapsVersion()) return true;
  // One immutable template for both eyes. Include all accepted centres, up to
  // ±1.5 NDC. A gaze update only changes the origin of a GPU copy.
  const uint32_t w = xr_->eyeWidth(0), h = xr_->eyeHeight(0);
  const auto grid = xr_->tileGrid({w, h});
  if (!grid.known() || w != uint32_t(xr_->eyeWidth(1)) || h != uint32_t(xr_->eyeHeight(1))) {
    std::fprintf(stderr, "Shading rate: expected equal eye sizes and a known tile grid\n");
    return false;
  }
  const uint32_t width = 2 * ((5 * w + 31) / 32 + 1), height = 2 * ((5 * h + 31) / 32 + 1);
  gpu_->retire(pattern_);
  if (!gpu_->createImage(width, height, 1, VK_FORMAT_R8_UINT,
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         pattern_, "shading rate template")) return false;
  GpuBuffer staging;
  if (!gpu_->createBuffer(width * height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging,
                          "shading rate upload", true)) return false;
  fillPattern(static_cast<uint8_t*>(staging.mapped), width, height, fov, grid);
  gpu_->flush(staging, 0, width * height);
  VkCommandBuffer cmd = gpu_->beginOneShot();
  if (!cmd) {
    gpu_->destroyNow(staging);
    return false;
  }
  auto barrier = transition(pattern_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            0, VK_ACCESS_TRANSFER_WRITE_BIT);
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &barrier);
  VkBufferImageCopy copy{};
  copy.imageSubresource = kColorLayer;
  copy.imageExtent = {width, height, 1};
  vkCmdCopyBufferToImage(cmd, staging.buffer, pattern_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  barrier = transition(pattern_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &barrier);
  const auto submitted = gpu_->submitOneShot(cmd);
  gpu_->retire(staging);
  if (!submitted) return false;
  patternVersion_ = fov.mapsVersion();
  return true;
}

void EyeTargets::recordRates(VkCommandBuffer cmd, const EyeFrame& eyes) {
  if (!gpu_->caps().attachmentRate) return;
  VkImageMemoryBarrier before[2], after[2];
  VkImageCopy copies[2]{};
  uint32_t count = 0;
  for (int i = 0; i < eyes.count; ++i) {
    const auto& eye = eyes.eyes[i];
    if (!eye.useRate) continue;
    auto& dst = rates_[i][eye.index];
    const auto c = eye.rateCentre;
    if (dst.version == patternVersion_ && dst.centre.x == c.x && dst.centre.y == c.y) continue;
    auto& copy = copies[count];
    copy.srcSubresource = copy.dstSubresource = kColorLayer;
    copy.srcOffset = {int(pattern_.width / 2) - c.x / 8, int(pattern_.height / 2) - c.y / 8, 0};
    copy.extent = {dst.image.width, dst.image.height, 1};
    before[count] = transition(dst.image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               0, VK_ACCESS_TRANSFER_WRITE_BIT);
    after[count] = transition(dst.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kRateLayout,
                              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR);
    dst.version = patternVersion_;
    dst.centre = c;
    ++count;
  }
  if (!count) return;
  vkCmdPipelineBarrier(cmd, kReadRates, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, count, before);
  for (uint32_t i = 0; i < count; ++i)
    vkCmdCopyImage(cmd, pattern_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, before[i].image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copies[i]);
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, kReadRates, 0, 0, nullptr, 0, nullptr, count, after);
}

void EyeTargets::abandonRates() {
  for (auto& eye : rates_)
    for (auto& rate : eye) rate.version = 0;
}

EyePass EyeTargets::beginEye(VkCommandBuffer cmd, int eye, const EyeImage& image,
                             const VkClearColorValue& clear, Background background) {
  const bool smooth = background == Background::Smooth;
  const bool depth = smooth || (background == Background::Mesh && depthState_ == Images::Ready);
  const Set& set = sets_[depth];
  const bool plain = set.plain && !image.densityMap && !image.useRate;
  VkClearValue values[2]{};
  values[0].color = clear;
  values[1].depthStencil.depth = 1.0f;
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = plain ? set.plain : set.main;
  if (!plain && background == Background::Surround && surround_) begin.renderPass = surround_;
  begin.framebuffer = (plain ? set.plainFramebuffers : set.framebuffers)[eye][image.index];
  if (smooth) {
    begin.renderPass = smoothPass_;
    begin.framebuffer = smoothFramebuffer_;
  }
  begin.renderArea = image.area;
  begin.clearValueCount = depth ? 2 : 1;
  begin.pClearValues = values;
  VkSubpassBeginInfo subpass{VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO};
  subpass.contents = VK_SUBPASS_CONTENTS_INLINE;
  vkCmdBeginRenderPass2(cmd, &begin, &subpass);

  VkViewport viewport{};
  viewport.x = static_cast<float>(image.area.offset.x);
  viewport.y = static_cast<float>(image.area.offset.y);
  viewport.width = static_cast<float>(image.area.extent.width);
  viewport.height = static_cast<float>(image.area.extent.height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &image.area);
  return {!image.densityMap && !image.useRate, depth, smooth};
}

void EyeTargets::endEye(VkCommandBuffer cmd, const EyeImage& image) {
  VkSubpassEndInfo end{VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
  // The density map's offset applies to the whole pass, given at its end.
  VkSubpassFragmentDensityMapOffsetEndInfoQCOM offset{
      VK_STRUCTURE_TYPE_SUBPASS_FRAGMENT_DENSITY_MAP_OFFSET_END_INFO_QCOM};
  if (foveated_ && image.densityMap) {
    offset.fragmentDensityOffsetCount = 1;
    offset.pFragmentDensityOffsets = &image.densityOffset;
    end.pNext = &offset;
  }
  vkCmdEndRenderPass2(cmd, &end);
}
