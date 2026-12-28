// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "picture_glow.h"

#include "offscreen_pass.h"
#include "pipelines.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/afterglow_pool.frag.h"
#include "shaders/glow_down.frag.h"
#include "shaders/glow_ease.frag.h"

#include <algorithm>
#include <cmath>

namespace {

// The glows' texels: half floats, so that small steps of the glow add up.
constexpr VkFormat kGlowFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
static_assert(PictureGlow::kCaptureSize == 4 * PictureGlow::kGlowSize, "glow_ease.frag averages 4 x 4");
// How fast the glow follows the picture: the time it takes to come within
// 1/e of a new one, and after how many of those it goes the rest of the way.
constexpr double kEaseSeconds = 0.2;
constexpr double kSettledAfter = 8.0;
// How long the picture's light takes to come in from its first capture.
constexpr double kLightIn = 1.0;

// shaders/glow_down.frag's and glow_ease.frag's push constants.
struct DownPush {
  float step[4];
};
struct EasePush {
  float step[4];
};

template <typename T>
void push(VkCommandBuffer cmd, const Pipelines& pipelines, const T& data) {
  vkCmdPushConstants(cmd, pipelines.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof data, &data);
}

}  // namespace

PictureGlow::~PictureGlow() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  std::vector<VkFramebuffer> framebuffers;
  std::vector<VkImageView> views;
  for (int i = 0; i < 2; ++i) {
    framebuffers.insert(framebuffers.end(), glowTargets_[i].begin(), glowTargets_[i].end());
    for (const Texture& t : glowLevels_[i]) views.push_back(t.view);
  }
  framebuffers.push_back(captureTarget_);
  framebuffers.push_back(floorTarget_);
  gpu_->retire([d, framebuffers, views, pass = glowPass_,
                pipelines = std::vector<VkPipeline>{downPipeline_, easePipeline_, floorPipeline_}] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkFramebuffer f : framebuffers)
      if (f) vkDestroyFramebuffer(d, f, nullptr);
    for (VkImageView v : views)
      if (v) vkDestroyImageView(d, v, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
  gpu_->retire(captureImage_);
  gpu_->retire(floorImage_);
  for (GpuImage& g : glowImages_) gpu_->retire(g);
}

void PictureGlow::init(GpuContext& gpu, const Pipelines& pipelines, VkRenderPass plainPass,
                       VkFormat format) {
  gpu_ = &gpu;
  pipelines_ = &pipelines;
  plainPass_ = plainPass;
  format_ = format;
}

bool PictureGlow::createCapture() {
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (!gpu_->createImage(kCaptureSize, kCaptureSize, 1, format_, usage, captureImage_, "picture glow capture") ||
      !readback_.create(*gpu_, kCaptureSize, format_, "picture glow readback") ||
      !createOffscreenFramebuffer(*gpu_, plainPass_, captureImage_.view, kCaptureSize, kCaptureSize,
                                  captureTarget_, "picture glow capture"))
    return false;
  capture_.image = captureImage_.image;
  capture_.view = captureImage_.view;
  capture_.width = capture_.height = kCaptureSize;
  return true;
}

bool PictureGlow::createGlow() {
  if (!createImages()) return false;
  constexpr VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  easePipeline_ = fullscreenPipeline(*gpu_, pipelines_->layout(), glowPass_, kSpirv_glow_ease_frag,
                                     sizeof(kSpirv_glow_ease_frag), 0, rgba, "picture glow ease");
  return easePipeline_;
}

bool PictureGlow::createAfterglow() {
  constexpr VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  downPipeline_ = fullscreenPipeline(*gpu_, pipelines_->layout(), glowPass_, kSpirv_glow_down_frag,
                                     sizeof(kSpirv_glow_down_frag), 0, rgba, "picture glow down");
  floorPipeline_ = fullscreenPipeline(*gpu_, pipelines_->layout(), glowPass_, kSpirv_afterglow_pool_frag,
                                      sizeof(kSpirv_afterglow_pool_frag), 0, rgba, "picture glow floor");
  return downPipeline_ && floorPipeline_;
}

bool PictureGlow::createImages() {
  GpuContext& gpu = *gpu_;
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (!gpu.createImage(kGlowSize, kGlowSize, kGlowLevels, kGlowFormat, usage, glowImages_[0], "picture glow") ||
      !gpu.createImage(kGlowSize, kGlowSize, kGlowLevels, kGlowFormat, usage, glowImages_[1], "picture glow") ||
      !createOffscreenPass(gpu, kGlowFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, glowPass_,
                           "picture glow pass") ||
      !gpu.createImage(kFloorWidth, kFloorHeight, 1, kGlowFormat, usage, floorImage_, "picture glow floor") ||
      !createOffscreenFramebuffer(gpu, glowPass_, floorImage_.view, kFloorWidth, kFloorHeight, floorTarget_,
                                  "picture glow floor"))
    return false;
  floor_.image = floorImage_.image;
  floor_.view = floorImage_.view;
  floor_.width = kFloorWidth;
  floor_.height = kFloorHeight;
  for (int i = 0; i < 2; ++i) {
    if (!createLevels(glowImages_[i], glowPass_, glowLevels_[i], glowTargets_[i])) return false;
    glows_[i].image = glowImages_[i].image;
    glows_[i].view = glowImages_[i].view;
    glows_[i].width = glows_[i].height = kGlowSize;
    glows_[i].levels = kGlowLevels;
  }
  return true;
}

bool PictureGlow::createLevels(const GpuImage& image, VkRenderPass pass, std::vector<Texture>& levels,
                               std::vector<VkFramebuffer>& targets) {
  for (uint32_t i = 0; i < image.levels; ++i) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image.image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = image.format;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1};
    Texture level;
    level.image = image.image;
    level.width = level.height = std::max(1u, image.width >> i);
    if (!gpu_->check(vkCreateImageView(gpu_->device(), &info, nullptr, &level.view), "picture glow level"))
      return false;
    levels.push_back(level);
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    const bool ok = createOffscreenFramebuffer(*gpu_, pass, level.view, level.width, level.height,
                                               framebuffer, "picture glow level");
    targets.push_back(ok ? framebuffer : VK_NULL_HANDLE);
    if (!ok) return false;
  }
  return true;
}

bool PictureGlow::beginCapture(const GpuContext::FrameSlot& slot, const void* look, size_t bytes, uint32_t size) {
  if (captureState_ == State::Empty) captureState_ = createCapture() ? State::Ready : State::Failed;
  if (captureState_ != State::Ready) return false;
  const auto* begin = static_cast<const uint8_t*>(look);
  if (size == readback_.size() && look_.size() == bytes && std::equal(begin, begin + bytes, look_.begin()))
    return false;
  readback_.setSize(size);
  look_.assign(begin, begin + bytes);
  // After the last frame's reads of the capture.
  vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
  const VkRect2D area{{0, 0}, {size, size}};
  beginOffscreenPass(slot.cmd, plainPass_, captureTarget_, area, true);
  setViewport(slot.cmd, area);
  return true;
}

void PictureGlow::down(VkCommandBuffer cmd, int glow, uint32_t level) {
  const Texture& source = glowLevels_[glow][level - 1];
  const Texture& target = glowLevels_[glow][level];
  const VkRect2D area{{0, 0}, {target.width, target.height}};
  beginOffscreenPass(cmd, glowPass_, glowTargets_[glow][level], area, false);
  setViewport(cmd, area);
  pipelines_->bindTextures(cmd, &source, Pipelines::kChroma);
  const DownPush p{{1.0f / static_cast<float>(source.width), 1.0f / static_cast<float>(source.height),
                    1.0f / static_cast<float>(target.width), 1.0f / static_cast<float>(target.height)}};
  push(cmd, *pipelines_, p);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
}

void PictureGlow::endCapture(const GpuContext::FrameSlot& slot, double now, double shownSince) {
  VkCommandBuffer cmd = slot.cmd;
  vkCmdEndRenderPass(cmd);
  imageBarrier(cmd, captureImage_.image, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
               VK_ACCESS_SHADER_READ_BIT);
  readback_.copy(slot, captureImage_.image);
  progress_.capturedAt = now;
  // Between a baked room and Afterglow, seed the glow from the new capture
  // even if paused, rather than blending from the other's.
  if (progress_.size != readback_.size() || progress_.glow == Glow::Dark) {
    progress_.size = readback_.size();
    progress_.glow = Glow::Captured;
    progress_.litAt = shownSince;
  } else if (progress_.glow == Glow::Settled) {
    // Easing from here: its clock starts at this capture, not at the step
    // that settled the glow, however long ago that was.
    progress_.glow = Glow::Easing;
    progress_.easedAt = now;
  }
}

void PictureGlow::ease(VkCommandBuffer cmd, double now) {
  if (progress_.glow == Glow::Dark || progress_.glow == Glow::Settled) return;
  if (glowState_ == State::Empty) glowState_ = createGlow() ? State::Ready : State::Failed;
  const bool room = progress_.size == kRoomSize;
  if (glowState_ == State::Ready && !room && !floorPipeline_ && !createAfterglow()) glowState_ = State::Failed;
  if (glowState_ != State::Ready) return;
  // The first glow is the capture itself: the picture's light comes in from
  // nothing over it (light()). The last step goes the rest of the way,
  // which half floats would not quite cover.
  const bool first = progress_.glow == Glow::Captured;
  const bool last = now - progress_.capturedAt >= kSettledAfter * kEaseSeconds;
  const double since = std::max(0.0, now - progress_.easedAt);
  // Nothing to step yet: the capture that started the easing is this
  // frame's.
  if (!first && !last && since <= 0.0) return;
  const float share = first || last ? 1.0f : static_cast<float>(1.0 - std::exp(-since / kEaseSeconds));
  const int from = progress_.current, to = 1 - from;
  const uint32_t size = progress_.size / 4;
  const VkRect2D area{{0, 0}, {size, size}};
  beginOffscreenPass(cmd, glowPass_, glowTargets_[to][0], area, false);
  setViewport(cmd, area);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, easePipeline_);
  pipelines_->bindTextures(cmd, first ? &capture_ : &glowLevels_[from][0], Pipelines::kChroma, &capture_);
  const float texel = 1.0f / static_cast<float>(kCaptureSize);
  push(cmd, *pipelines_, EasePush{{share, texel, texel, room ? 1.0f : 0.0f}});
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
  if (!room) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, downPipeline_);
    for (uint32_t level = 1; level < kGlowLevels; ++level) down(cmd, to, level);
  }
  progress_.current = to;
  progress_.easedAt = now;
  floorFor_.clear();
  // The first step is the capture itself: settled at once.
  progress_.glow = first || last ? Glow::Settled : Glow::Easing;
}

void PictureGlow::lightFloor(VkCommandBuffer cmd, uint32_t offset, const void* screen, size_t bytes) {
  const Texture* from = glow();
  if (!from) return;
  const auto* begin = static_cast<const uint8_t*>(screen);
  if (floorFor_.size() == bytes && std::equal(begin, begin + bytes, floorFor_.begin())) return;
  floorFor_.assign(begin, begin + bytes);
  // After the last frame's reads of it.
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       0, 0, nullptr, 0, nullptr, 0, nullptr);
  const VkRect2D area{{0, 0}, {kFloorWidth, kFloorHeight}};
  beginOffscreenPass(cmd, glowPass_, floorTarget_, area, false);
  setViewport(cmd, area);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, floorPipeline_);
  pipelines_->bindTextures(cmd, from, Pipelines::kSky);
  vkCmdPushConstants(cmd, pipelines_->layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, offset,
                     static_cast<uint32_t>(bytes), screen);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
}

void PictureGlow::forget() {
  progress_.glow = Glow::Dark;
  look_.clear();
  floorFor_.clear();
  readback_.discard();
}

float PictureGlow::light(double now) const {
  if (progress_.glow == Glow::Dark) return 0.0f;
  const float f = static_cast<float>(std::clamp((now - progress_.litAt) / kLightIn, 0.0, 1.0));
  return f * f * (3.0f - 2.0f * f);
}

const Texture* PictureGlow::glow() const {
  if (progress_.glow != Glow::Easing && progress_.glow != Glow::Settled) return nullptr;
  const int i = progress_.current;
  return progress_.size == kRoomSize ? &glowLevels_[i][0] : &glows_[i];
}

void PictureGlow::submitted(uint64_t value) {
  submitted_ = progress_;
  readback_.submitted(value);
}

void PictureGlow::abandoned() {
  // Nothing recorded this frame was done: captured and eased again in the next one.
  progress_ = submitted_;
  look_.clear();
  floorFor_.clear();
  readback_.abandoned();
}
