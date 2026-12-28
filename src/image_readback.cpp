// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "image_readback.h"

#include "offscreen_pass.h"

#include <algorithm>
#include <cassert>
#include <cstring>

ImageReadback::~ImageReadback() {
  if (!gpu_) return;
  for (GpuBuffer& b : buffers_) gpu_->retire(b);
}

bool ImageReadback::create(GpuContext& gpu, uint32_t size, VkFormat format, const char* what) {
  gpu_ = &gpu;
  for (GpuBuffer& b : buffers_)
    if (!gpu.createBuffer(size * size * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, b, what)) return false;
  bytes_.resize(size * size * 4);
  setSize(size);
  pixels_.bgr = format == VK_FORMAT_B8G8R8A8_SRGB;
  return true;
}

void ImageReadback::setSize(uint32_t size) {
  assert(size > 0 && size * size * 4 <= bytes_.size());
  if (size == size_) return;
  discard();
  size_ = size;
  pixels_.stride = size * 4;
}

void ImageReadback::copy(const GpuContext::FrameSlot& slot, VkImage image, uint32_t level) {
  VkCommandBuffer cmd = slot.cmd;
  // After the slot's last copy into its buffer.
  VkMemoryBarrier last{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  last.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  last.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &last, 0,
                       nullptr, 0, nullptr);
  imageBarrier(cmd, image, level, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
  region.imageExtent = {size_, size_, 1};
  vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffers_[slot.index].buffer, 1,
                         &region);
  imageBarrier(cmd, image, level, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                       nullptr, 0, nullptr);
  copy_[slot.index] = Copy::Recording;
}

void ImageReadback::collect() {
  constexpr int kSlots = GpuContext::kFramesInFlight;
  if (std::find(copy_, copy_ + kSlots, Copy::Pending) == copy_ + kSlots) return;
  const uint64_t done = gpu_->completed();
  int newest = -1;
  for (int i = 0; i < kSlots; ++i)
    if (copy_[i] == Copy::Pending && copied_[i] <= done && (newest < 0 || copied_[i] > copied_[newest]))
      newest = i;
  if (newest < 0) return;
  // Older copies not read yet are dropped: none is read after a newer one.
  for (int i = 0; i < kSlots; ++i)
    if (copy_[i] == Copy::Pending && copied_[i] <= copied_[newest]) copy_[i] = Copy::None;
  const GpuBuffer& buffer = buffers_[newest];
  if (!buffer.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = buffer.memory;
    range.size = VK_WHOLE_SIZE;
    if (!gpu_->check(vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range), "image readback")) return;
  }
  std::memcpy(bytes_.data(), buffer.mapped, pixels_.stride * size_);
  pixels_.pixels = bytes_.data();
  ++pixels_.serial;
}

void ImageReadback::discard() {
  for (Copy& c : copy_) c = Copy::None;
  pixels_.pixels = nullptr;
}

void ImageReadback::submitted(uint64_t value) {
  for (int i = 0; i < GpuContext::kFramesInFlight; ++i)
    if (copy_[i] == Copy::Recording) {
      copy_[i] = Copy::Pending;
      copied_[i] = value;
    }
}

void ImageReadback::abandoned() {
  for (Copy& c : copy_)
    if (c == Copy::Recording) c = Copy::None;
}
