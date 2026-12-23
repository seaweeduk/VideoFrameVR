// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"

#include <cstddef>
#include <cstdint>

// Offscreen passes outside the eye passes: one colour attachment, all of it
// drawn (loadOp DONT_CARE) and stored, from initialLayout to finalLayout.
// Its writes wait for earlier work in `waitFor`, and are made visible to
// `readAccess` in `readBy` after it.
bool createOffscreenPass(GpuContext& gpu, VkFormat format, VkImageLayout initialLayout,
                         VkImageLayout finalLayout, VkPipelineStageFlags waitFor,
                         VkPipelineStageFlags readBy, VkAccessFlags readAccess, VkRenderPass& pass,
                         const char* what);

// A framebuffer of pass over one view, width x height.
bool createOffscreenFramebuffer(GpuContext& gpu, VkRenderPass pass, VkImageView view, uint32_t width,
                                uint32_t height, VkFramebuffer& framebuffer, const char* what);

// A pipeline drawing fragment over all of pass's one colour attachment
// (fullscreen.vert) through writeMask; viewport and scissor dynamic.
VkPipeline fullscreenPipeline(GpuContext& gpu, VkPipelineLayout layout, VkRenderPass pass,
                              const uint32_t* fragment, size_t fragmentBytes,
                              VkPipelineCreateFlags flags, VkColorComponentFlags writeMask,
                              const char* what);

// Begins `pass` on `framebuffer` over `area`, cleared to black or not.
void beginOffscreenPass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer, VkRect2D area,
                        bool clear);
// The viewport and scissor: `area`.
void setViewport(VkCommandBuffer cmd, VkRect2D area);
// A layout change of one level of image, after srcStage's srcAccess and
// before dstStage's dstAccess.
void imageBarrier(VkCommandBuffer cmd, VkImage image, uint32_t level, VkImageLayout from,
                  VkImageLayout to, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
                  VkPipelineStageFlags dstStage, VkAccessFlags dstAccess);
