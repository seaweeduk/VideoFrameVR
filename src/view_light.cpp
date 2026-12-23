// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "view_light.h"

ViewLight::~ViewLight() {
  if (!gpu_) return;
  if (framebuffer_)
    gpu_->retire([d = gpu_->device(), f = framebuffer_] { vkDestroyFramebuffer(d, f, nullptr); });
  gpu_->retire(image_);
  gpu_->retire(pixels_);
}

void ViewLight::init(GpuContext& gpu, VkRenderPass pass, VkFormat format) {
  gpu_ = &gpu;
  pass_ = pass;
  format_ = format;
}

bool ViewLight::create() {
  const auto [w, h] = area.extent;
  if (!gpu_->createImage(w, h, 1, format_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT, image_, "view light") ||
      !gpu_->createBuffer(w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, pixels_, "view light pixels"))
    return false;
  VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  info.renderPass = pass_;
  info.attachmentCount = 1;
  info.pAttachments = &image_.view;
  info.width = w;
  info.height = h;
  info.layers = 1;
  return gpu_->check(vkCreateFramebuffer(gpu_->device(), &info, nullptr, &framebuffer_), "view light");
}

void ViewLight::read() {
  if (!pixels_.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = pixels_.memory;
    range.size = VK_WHOLE_SIZE;
    if (!gpu_->check(vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range), "view light pixels")) return;
  }
  const auto* rgba = static_cast<const uint8_t*>(pixels_.mapped);
  const int red = image_.format == VK_FORMAT_B8G8R8A8_SRGB ? 2 : 0;
  const auto [width, height] = area.extent;
  const Mat4 toRoom = rotation(sampleEye_.orientation);
  PictureLights sample{};
  float total = 0;
  for (unsigned y = 0; y < height; ++y) {
    const float ty = sampleEye_.tanUp + (sampleEye_.tanDown - sampleEye_.tanUp) * ((y + 0.5f) / height);
    for (unsigned x = 0; x < width; ++x, rgba += 4) {
      const float tx = sampleEye_.tanLeft + (sampleEye_.tanRight - sampleEye_.tanLeft) * ((x + 0.5f) / width);
      const float invLength = 1.f / std::sqrt(tx * tx + ty * ty + 1.f);
      // Equal areas on the sample plane cover less solid angle towards the edges.
      const float weight = invLength * invLength * invLength;
      total += weight;
      const Vec3 rgb{float(rgba[red] * rgba[red]), float(rgba[1] * rgba[1]), float(rgba[2-red] * rgba[2-red])};
      PictureLight& half = sample[x >= width / 2];
      half.colour = half.colour + rgb * weight;
      const float brightness = dot(rgb, {0.2126f, 0.7152f, 0.0722f});
      half.direction = half.direction + Vec3{tx, ty, -1} * (invLength * brightness * weight);
    }
  }
  const float scale = 1.f / (255.f * 255.f * total);
  for (size_t i = 0; i < sampled_.size(); ++i) {
    sampled_[i].colour = sample[i].colour * scale;
    sampledMoments_[i] = transformDir(toRoom, sample[i].direction) * scale;
  }
}

void ViewLight::ease(double now) {
  const double seconds = nextSample_ ? now - easedAt_ : 0;
  easedAt_ = now;
  for (size_t i = 0; i < shown_.size(); ++i) {
    shown_[i].colour = easedToward(shown_[i].colour, sampled_[i].colour, seconds);
    shownMoments_[i] = easedToward(shownMoments_[i], sampledMoments_[i], seconds);
    shown_[i].direction = normalize(shownMoments_[i]);
  }
}

bool ViewLight::begin(const GpuContext::FrameSlot& slot, double now, bool wanted) {
  if (state_ == State::Pending && slot.index == slot_) {
    if (wanted && nextSample_) read();
    state_ = State::Idle;
  }
  if (!wanted) {
    nextSample_.reset();
    sampled_ = shown_ = {};
    sampledMoments_ = shownMoments_ = {};
    return false;
  }
  ease(now);
  if (state_ == State::Empty) state_ = create() ? State::Idle : State::Failed;
  if (state_ != State::Idle || (nextSample_ && now < *nextSample_)) return false;
  nextSample_ = now + kLightSampleEvery;
  slot_ = slot.index;
  state_ = State::Recording;
  VkClearValue clear{};
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass_;
  begin.framebuffer = framebuffer_;
  begin.renderArea = area;
  begin.clearValueCount = 1;
  begin.pClearValues = &clear;
  vkCmdBeginRenderPass(slot.cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport viewport{0, 0, float(area.extent.width), float(area.extent.height), 0, 1};
  vkCmdSetViewport(slot.cmd, 0, 1, &viewport);
  vkCmdSetScissor(slot.cmd, 0, 1, &area);
  return true;
}

void ViewLight::end(VkCommandBuffer cmd, const EyeMatrices& eye) {
  sampleEye_ = eye;
  vkCmdEndRenderPass(cmd);
  VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  image.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  image.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  image.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  image.image = image_.image;
  image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &image);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {area.extent.width, area.extent.height, 1};
  vkCmdCopyImageToBuffer(cmd, image.image, image.newLayout, pixels_.buffer, 1, &copy);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                       0, 1, &host, 0, nullptr, 0, nullptr);
}
