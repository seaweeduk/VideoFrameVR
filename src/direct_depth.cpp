// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "direct_depth.h"

#include "offscreen_pass.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/depth_focus_ycbcr.frag.h"
#include "shaders/depth_patch.frag.h"
#include "shaders/depth_patch_hdr.frag.h"
#include "shaders/depth_patch_tp10.frag.h"
#include "shaders/depth_patch_tp10_hdr.frag.h"
#include "shaders/depth_patch_ycbcr.frag.h"
#include "shaders/depth_thumb_tp10.frag.h"

#include <algorithm>
#include <cstdio>

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R32_SFLOAT;

// depth_patch.frag's push constants.
struct Push {
  float rect[4];
  float yuvRange[4];
  float yuvMatrix[4];
  float start[2];
  float eyeScale[2];
  float eyeOffset[2];
  float alphaCenter[2];
  float alphaScale[2];
  float step;
  float fisheyeFov;
  int32_t mode, projection, flip, alphaPacked;
  float greenKey;
  int32_t tvGamma;  // the HDR builds': HLG
  float keyColour, keyCut;
};
static_assert(sizeof(Push) <= 128, "the push constants Vulkan guarantees");

// Whether the patch's image ends with the thumbnail.
bool thumbnail(const DepthPatch& patch) { return patch.thumbnail && !patch.maskProbe && !patch.keyPick; }

}  // namespace

DirectDepth::~DirectDepth() {
  if (!gpu_) return;
  if (const Queued* queued = std::get_if<Queued>(&draw_)) direct_->unpin(*queued->frame, 0);
  VkDevice d = gpu_->device();
  VkRenderPass pass = pass_;
  VkFramebuffer framebuffer = framebuffer_;
  VkBuffer buffer = buffer_;
  VkDeviceMemory memory = memory_;
  gpu_->retire([d, pass, framebuffer, buffer, memory] {
    if (framebuffer) vkDestroyFramebuffer(d, framebuffer, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
    if (buffer) vkDestroyBuffer(d, buffer, nullptr);
    if (memory) vkFreeMemory(d, memory, nullptr);
  });
  gpu_->retire(image_);
}

bool DirectDepth::init(GpuContext& gpu, DirectVideo& direct, int width, int rows) {
  if (!direct.available()) return false;
  gpu_ = &gpu;
  direct_ = &direct;
  width_ = static_cast<uint32_t>(width);
  rows_ = static_cast<uint32_t>(rows);
  VkDevice d = gpu.device();
  if (!gpu.createImage(width_, rows_, 1, kFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, image_,
                       "focus patch image"))
    return false;

  // The last copy is done reading before the pass writes again.
  // The copy after the pass reads what it wrote.
  if (!createOffscreenPass(gpu, kFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT, pass_, "focus patch pass") ||
      !createOffscreenFramebuffer(gpu, pass_, image_.view, width_, rows_, framebuffer_,
                                  "focus patch framebuffer"))
    return false;

  // depth_patch.frag's builds for each kind of frame.
  DirectPipelines::Builds builds;
  builds.planes = {kSpirv_depth_patch_frag, sizeof(kSpirv_depth_patch_frag)};
  builds.tp10 = {kSpirv_depth_patch_tp10_frag, sizeof(kSpirv_depth_patch_tp10_frag)};
  builds.tp10Thumbnail = {kSpirv_depth_thumb_tp10_frag, sizeof(kSpirv_depth_thumb_tp10_frag)};
  builds.ycbcr = {kSpirv_depth_patch_ycbcr_frag, sizeof(kSpirv_depth_patch_ycbcr_frag)};
  builds.q08cFocus = {kSpirv_depth_focus_ycbcr_frag, sizeof(kSpirv_depth_focus_ycbcr_frag)};
  builds.hdr = {kSpirv_depth_patch_hdr_frag, sizeof(kSpirv_depth_patch_hdr_frag)};
  builds.tp10Hdr = {kSpirv_depth_patch_tp10_hdr_frag, sizeof(kSpirv_depth_patch_tp10_hdr_frag)};
  DirectPipelines::Missing missing;
  if (!pipelines_.init(gpu, direct, pass_, sizeof(Push), VK_COLOR_COMPONENT_R_BIT, builds,
                       "focus patch layout", "focus patch pipeline", missing))
    return false;
  if (missing.tp10) std::printf("Focus: no automatic focus on Main 10 video\n");
  if (missing.q08c) std::printf("Focus: no automatic focus on some 8-bit video\n");
  if (missing.hdr) std::printf("Focus: no automatic focus on some HDR video\n");

  // Read back by the CPU: cached memory if there is such.
  VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bufferInfo.size = sizeof(float) * width_ * rows_;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (!gpu.check(vkCreateBuffer(d, &bufferInfo, nullptr, &buffer_), "focus patch buffer")) return false;
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(d, buffer_, &req);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = gpu.memoryType(
      req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  if (alloc.memoryTypeIndex == UINT32_MAX)
    alloc.memoryTypeIndex = gpu.memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      !gpu.check(vkAllocateMemory(d, &alloc, nullptr, &memory_), "focus patch memory") ||
      !gpu.check(vkBindBufferMemory(d, buffer_, memory_, 0), "focus patch memory") ||
      !gpu.check(vkMapMemory(d, memory_, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&mapped_)),
                 "mapping the focus patch"))
    return false;
  VkPhysicalDeviceMemoryProperties props;
  vkGetPhysicalDeviceMemoryProperties(gpu.physicalDevice(), &props);
  coherent_ = (props.memoryTypes[alloc.memoryTypeIndex].propertyFlags &
               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
  cached_ = (props.memoryTypes[alloc.memoryTypeIndex].propertyFlags &
             VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
  gpu.countAllocation(req.size);
  return true;
}

DepthPatchDrawer* DirectDepth::source(DirectFrame* frame) {
  source_ = gpu_ && frame && pipelines_.usable(*frame) ? frame : nullptr;
  return source_ ? this : nullptr;
}

bool DirectDepth::draw(const DepthPatch& patch) {
  const int rows = patch.keyPick ? patch.height
                                 : patch.eyeRows() + (thumbnail(patch) ? DepthEstimator::kThumbH : 0);
  if (!source_ || std::holds_alternative<Queued>(draw_) || patch.imageWidth() > static_cast<int>(width_) || rows > static_cast<int>(rows_))
    return false;
  draw_ = Queued{source_, patch};
  direct_->pin(*source_);
  return true;
}

void DirectDepth::submit() {
  const Queued* queued = std::get_if<Queued>(&draw_);
  if (!queued) return;
  DirectFrame& frame = *queued->frame;
  const DepthPatch patch = queued->patch;
  VkCommandBuffer cmd = gpu_->beginOneShot();
  if (!cmd) {
    direct_->unpin(frame, 0);
    draw_ = Failed{};
    return;
  }
  direct_->recordBarriers(cmd, frame, true);
  const int w = patch.width, h = patch.height;
  // The eye patches (KeyPicker's one row), then the thumbnail, if any.
  const int tiles = patch.keyPick ? 1 : 2 * patch.points;
  const bool withThumbnail = thumbnail(patch);
  const uint32_t rows = static_cast<uint32_t>(
      patch.keyPick ? h : patch.eyeRows() + (withThumbnail ? DepthEstimator::kThumbH : 0));
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass_;
  begin.framebuffer = framebuffer_;
  begin.renderArea = {{0, 0}, {static_cast<uint32_t>(patch.imageWidth()), rows}};
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkPipelineLayout layout = pipelines_.layout(frame);
  VkPipeline pipeline = pipelines_.pipeline(frame);
  if (frame.q08c() >= 0 && !patch.keyPick && !patch.maskProbe && !patch.lumaOnly &&
      !patch.alphaPacked && patch.greenKey <= 0 && patch.keyCut <= 0) {
    if (VkPipeline focus = pipelines_.q08cFocus(frame.q08c())) pipeline = focus;
  }
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  pipelines_.bind(cmd, frame);
  // As DepthEstimator::request's draws: both eyes over the same angles,
  // rows 0.. left, then right (each point's pair, DepthPatch), then the
  // thumbnail of the left eye (or MaskProbe's two eyes, DepthPatch::maskProbe,
  // or KeyPicker's one row).
  Push p{};
  for (int i = 0; i < 4; ++i) {
    p.yuvRange[i] = frame.color().neutralRange[i];
    p.yuvMatrix[i] = frame.color().matrix[i];
  }
  p.eyeScale[0] = patch.sbs ? 0.5f : 1.0f;
  p.eyeScale[1] = patch.sbs ? 1.0f : 0.5f;
  // Without a packed mask its scale holds the focus search margins.
  const bool mask = patch.alphaPacked || patch.maskProbe;
  p.alphaScale[0] = mask ? patch.alphaScale[0] : static_cast<float>(patch.trimColumns);
  p.alphaScale[1] = mask ? patch.alphaScale[1] : static_cast<float>(patch.trimRows);
  p.step = patch.step;
  p.fisheyeFov = patch.fisheyeFov;
  p.projection = patch.projection;
  p.flip = patch.flip;
  p.alphaPacked = patch.alphaPacked;
  p.greenKey = patch.greenKey;
  p.tvGamma = frame.hdr() ? frame.color().hlg : frame.color().tvGamma;
  p.keyColour = patch.keyColour;
  p.keyCut = patch.keyCut;
  for (int part = 0; part < tiles + (withThumbnail ? 1 : 0); ++part) {
    const bool thumb = part == tiles;
    // Only the last draw needs the unrolled TP10 reads. Including them in
    // the eye patch shader slows even the draws without a thumbnail.
    if (thumb && frame.tp10() && !frame.hdr() && pipelines_.tp10Thumbnail())
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.tp10Thumbnail());
    const int point = part / 2;
    const int x = thumb ? 0 : point % patch.columns * w;
    const int y = thumb ? patch.eyeRows() : (point / patch.columns * 2 + part % 2) * h;
    std::copy_n(patch.starts[thumb ? 0 : point].data(), 2, p.start);
    const VkRect2D area{{x, y},
                        {static_cast<uint32_t>(thumb ? DepthEstimator::kThumbW : w),
                         static_cast<uint32_t>(thumb ? DepthEstimator::kThumbH : h)}};
    const VkViewport viewport{static_cast<float>(x), static_cast<float>(area.offset.y), static_cast<float>(area.extent.width),
                              static_cast<float>(area.extent.height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &area);
    p.rect[0] = static_cast<float>(x);
    p.rect[1] = static_cast<float>(area.offset.y);
    p.rect[2] = static_cast<float>(area.extent.width);
    p.rect[3] = static_cast<float>(area.extent.height);
    const int eye = thumb ? 0 : part % 2;
    p.eyeOffset[0] = thumb || !patch.sbs ? 0.0f : 0.5f * eye;
    p.eyeOffset[1] = thumb || patch.sbs ? 0.0f : 0.5f * eye;
    p.alphaCenter[0] = eye == 0 ? 0.5f : 0.0f;  // as SceneRenderer
    p.alphaCenter[1] = 0.0f;
    p.mode = patch.keyPick ? 3 : patch.maskProbe ? 2 : thumb ? 1 : patch.lumaOnly ? 4 : 0;
    if (patch.keyPick) {
      p.start[0] = patch.pickUv[0];
      p.start[1] = patch.pickUv[1];
      p.eyeOffset[0] = patch.pickPart[0];
      p.eyeOffset[1] = patch.pickPart[1];
      p.eyeScale[0] = patch.pickPart[2];
      p.eyeScale[1] = patch.pickPart[3];
    }
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdEndRenderPass(cmd);
  VkBufferImageCopy copy{};
  copy.bufferRowLength = static_cast<uint32_t>(patch.imageWidth());
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {copy.bufferRowLength, rows, 1};
  // A menu measurement can supersede focus while the worker is still
  // reading it. Lend only the tail of the buffer, beyond any menu draw.
  const uint32_t tail = width_ * DepthEstimator::kMenuRows;
  const bool lend = cached_ && coherent_ && patch.points == 1 && !patch.keyPick &&
                    !patch.maskProbe && tail + copy.bufferRowLength * rows <= width_ * rows_;
  const uint32_t offset = lend ? tail : 0;
  copy.bufferOffset = offset * sizeof(float);
  vkCmdCopyImageToBuffer(cmd, image_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1, &copy);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = buffer_;
  host.size = VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                       1, &host, 0, nullptr);
  direct_->recordBarriers(cmd, frame, false);
  // The frame's last submission gave its images back to the converter's side
  // first: the acquire above is ordered after that release.
  const uint64_t value = gpu_->submitOneShot(cmd, {direct_->useWait(frame)});
  direct_->unpin(frame, value);
  if (value) draw_ = InFlight{value, offset};
  else draw_ = Failed{};
}

bool DirectDepth::ready() {
  if (std::holds_alternative<Failed>(draw_)) return true;
  const InFlight* inFlight = std::get_if<InFlight>(&draw_);
  return inFlight && gpu_->completed() >= inFlight->value;
}

std::function<const float*()> DirectDepth::workerRead() {
  const InFlight* sent = std::get_if<InFlight>(&draw_);
  if (!sent) return {};
  const uint64_t value = sent->value;
  const float* pixels = mapped_ + sent->offset;
  const VkSemaphore timeline = gpu_->frameTimeline();
  draw_ = Idle{};
  return [this, timeline, value, pixels]() -> const float* {
    VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1;
    wait.pSemaphores = &timeline;
    wait.pValues = &value;
    if (vkWaitSemaphores(gpu_->device(), &wait, 50000000) != VK_SUCCESS) return nullptr;
    if (!coherent_) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = memory_;
      range.size = VK_WHOLE_SIZE;
      if (vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range) != VK_SUCCESS) return nullptr;
    }
    return pixels;
  };
}

const float* DirectDepth::borrowFocus() {
  const InFlight* sent = std::get_if<InFlight>(&draw_);
  if (!sent || !sent->offset) return nullptr;
  const float* pixels = mapped_ + sent->offset;
  draw_ = Idle{};
  return pixels;
}

const float* DirectDepth::values() {
  if (const float* focus = borrowFocus()) return focus;
  const bool drawn = std::holds_alternative<InFlight>(draw_);
  if (drawn || std::holds_alternative<Failed>(draw_)) draw_ = Idle{};
  if (!drawn) return nullptr;
  if (!coherent_) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = memory_;
    range.size = VK_WHOLE_SIZE;
    vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range);
  }
  return mapped_;
}
