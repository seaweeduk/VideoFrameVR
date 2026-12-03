#include "direct_depth.h"

#include "offscreen_pass.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/depth_patch.frag.h"
#include "shaders/depth_patch_tp10.frag.h"
#include "shaders/depth_patch_ycbcr.frag.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <vector>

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
  int32_t tvGamma;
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
  VkSampler sampler = sampler_;
  VkDescriptorSetLayout setLayout = setLayout_;
  std::vector<VkPipelineLayout> layouts{layout_, tp10Layout_};
  std::vector<VkPipeline> pipelines{pipeline_, tp10Pipeline_};
  layouts.insert(layouts.end(), std::begin(q08cLayout_), std::end(q08cLayout_));
  pipelines.insert(pipelines.end(), std::begin(q08cPipeline_), std::end(q08cPipeline_));
  VkFramebuffer framebuffer = framebuffer_;
  VkBuffer buffer = buffer_;
  VkDeviceMemory memory = memory_;
  gpu_->retire([d, pass, sampler, setLayout, layouts, pipelines, framebuffer, buffer, memory] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkPipelineLayout l : layouts)
      if (l) vkDestroyPipelineLayout(d, l, nullptr);
    if (setLayout) vkDestroyDescriptorSetLayout(d, setLayout, nullptr);
    if (sampler) vkDestroySampler(d, sampler, nullptr);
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

  // The planes as the eye passes sample them (DirectVideo), pushed per draw:
  // the full-size level, bilinear (the shader takes several taps).
  VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (!gpu.check(vkCreateSampler(d, &samplerInfo, nullptr, &sampler_), "focus patch sampler"))
    return false;
  VkDescriptorSetLayoutBinding bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    bindings[i].binding = i;
    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[i].descriptorCount = 1;
    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
  setInfo.bindingCount = 2;
  setInfo.pBindings = bindings;
  if (!gpu.check(vkCreateDescriptorSetLayout(d, &setInfo, nullptr, &setLayout_), "focus patch set layout"))
    return false;
  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
  auto makeLayout = [&](VkDescriptorSetLayout set, VkPipelineLayout& layout) {
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &set;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    return gpu.check(vkCreatePipelineLayout(d, &layoutInfo, nullptr, &layout), "focus patch layout");
  };
  if (!makeLayout(setLayout_, layout_)) return false;
  pipeline_ = fullscreenPipeline(gpu, layout_, pass_, kSpirv_depth_patch_frag,
                                 sizeof(kSpirv_depth_patch_frag), 0, VK_COLOR_COMPONENT_R_BIT,
                                 "focus patch pipeline");
  if (!pipeline_) return false;
  if (direct.acceptsQ10c()) {
    if (makeLayout(direct.tp10SetLayout(), tp10Layout_))
      tp10Pipeline_ = fullscreenPipeline(gpu, tp10Layout_, pass_, kSpirv_depth_patch_tp10_frag,
                                         sizeof(kSpirv_depth_patch_tp10_frag),
                                         VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT,
                                         VK_COLOR_COMPONENT_R_BIT, "focus patch pipeline");
    if (!tp10Pipeline_) std::printf("Focus: no automatic focus on Main 10 video\n");
  }
  if (direct.acceptsQ08c()) {
    bool all = true;
    for (int s = 0; s < kQ08cSitings; ++s) {
      if (makeLayout(direct.q08cSetLayouts()[s], q08cLayout_[s]))
        q08cPipeline_[s] = fullscreenPipeline(gpu, q08cLayout_[s], pass_, kSpirv_depth_patch_ycbcr_frag,
                                              sizeof(kSpirv_depth_patch_ycbcr_frag), 0,
                                              VK_COLOR_COMPONENT_R_BIT, "focus patch pipeline");
      all = all && q08cPipeline_[s];
    }
    if (!all) std::printf("Focus: no automatic focus on some 8-bit video\n");
  }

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
  gpu.countAllocation(req.size);
  return true;
}

DepthPatchDrawer* DirectDepth::source(DirectFrame* frame) {
  source_ = gpu_ && frame && (!frame->tp10() || tp10Pipeline_) &&
                    (frame->q08c() < 0 || q08cPipeline_[frame->q08c()])
                ? frame
                : nullptr;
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
  const int q08c = frame.q08c();
  const VkPipelineLayout layout = frame.tp10() ? tp10Layout_ : q08c >= 0 ? q08cLayout_[q08c] : layout_;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    frame.tp10() ? tp10Pipeline_ : q08c >= 0 ? q08cPipeline_[q08c] : pipeline_);
  if (frame.tp10()) {
    direct_->bindTp10(cmd, layout, frame);
  } else if (q08c >= 0) {
    // The one image, through the immutable sampler of its siting's set layout.
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, frame.texture().view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    gpu_->cmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &write);
  } else {
    VkDescriptorImageInfo images[2] = {};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                      {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; ++i) {
      images[i].sampler = sampler_;
      images[i].imageView = (i == 0 ? frame.texture() : frame.chroma()).view;
      images[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      writes[i].pImageInfo = &images[i];
    }
    gpu_->cmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, writes);
  }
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
  p.alphaScale[0] = patch.alphaScale[0];
  p.alphaScale[1] = patch.alphaScale[1];
  p.step = patch.step;
  p.fisheyeFov = patch.fisheyeFov;
  p.projection = patch.projection;
  p.flip = patch.flip;
  p.alphaPacked = patch.alphaPacked;
  p.greenKey = patch.greenKey;
  p.tvGamma = frame.color().tvGamma;
  p.keyColour = patch.keyColour;
  p.keyCut = patch.keyCut;
  for (int part = 0; part < tiles + (withThumbnail ? 1 : 0); ++part) {
    const bool thumb = part == tiles;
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
  if (value) draw_ = InFlight{value};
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
  const VkSemaphore timeline = gpu_->frameTimeline();
  draw_ = Idle{};
  return [this, timeline, value]() -> const float* {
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
    return mapped_;
  };
}

const float* DirectDepth::values() {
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
