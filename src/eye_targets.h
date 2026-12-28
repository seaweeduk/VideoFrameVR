// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"

#include <vulkan/vulkan.h>

#include <vector>

class XrContext;
class Foveation;
struct EyeImage;
struct EyeFrame;

// A pipeline must match both attachments, even if it ignores depth.
struct EyePass {
  bool plain;  // without a density map
  bool depth = false;
  bool smooth = false;  // a room alone, with kRoomSamples
};

// The eye render passes (render pass 2, one subpass) and a framebuffer for every eye swapchain
// image (at the eye size in use). Foveated eye images have two: with their density map, and without
// one for foveation Off, so that full rate costs no more than unfoveated.
// Each eye is drawn in one pass, begun and ended here
// (docs/vulkan-renderer.md, 2.4).
class EyeTargets {
 public:
  EyeTargets() = default;
  EyeTargets(const EyeTargets&) = delete;
  EyeTargets& operator=(const EyeTargets&) = delete;
  // Retires the render passes and framebuffers through GpuContext.
  ~EyeTargets();

  // Once the eye images exist (XrContext::createEyeImages).
  bool init(GpuContext& gpu, const XrContext& xr);
  // Framebuffers anew after a change of the eye images, their size in use
  // or their density maps (XrContext::eyeTargetsVersion); the old ones are
  // retired. Before beginEye().
  bool update(const Foveation& foveation, bool depth = false);
  void recordRates(VkCommandBuffer cmd, const EyeFrame& eyes);
  void abandonRates();
  // The pass of images drawn with a density map (EyeImage::densityMap), and
  // the one without; the same one where the eye images have no maps.
  VkRenderPass renderPass(bool depth = false) const { return sets_[depth].main; }
  VkRenderPass plainRenderPass(bool depth = false) const {
    return foveated_ ? sets_[depth].plain : sets_[depth].main;
  }

  // On a PC a room can be drawn with four samples per pixel, in a pass of its
  // own (Background::Smooth) before the eye's, which averages them.
  static constexpr VkSampleCountFlagBits kRoomSamples = VK_SAMPLE_COUNT_4_BIT;
  VkRenderPass smoothPass() const { return smoothPass_; }  // none on the Frame
  // Before beginEye(). Makes that pass's images, or retires them once they
  // aren't wanted. False: draw the room as usual.
  bool prepareSmooth(bool wanted);
  const GpuImage& smoothColour() const { return smoothColour_; }
  const GpuImage& smoothDepth() const { return smoothDepth_; }

  enum class Background { Clear, Mesh, Surround, Smooth };
  // Begins the pass with viewport and scissor on the image's render area.
  // Surround must overwrite that whole area: the pass can skip the clear.
  // If depth allocation failed the caller gets a colour-only pass and
  // must skip the mesh.
  EyePass beginEye(VkCommandBuffer cmd, int eye, const EyeImage& image, const VkClearColorValue& clear,
                   Background background);
  // Ends it, with the image's density map offset if it has a map.
  void endEye(VkCommandBuffer cmd, const EyeImage& image);
  bool foveated() const { return foveated_; }
  VkFormat format() const;

 private:
  VkRenderPass createPass(GpuContext& gpu, VkFormat format, bool density, Background background);
  bool prepareDepth();
  bool makeFramebuffers(bool depth);
  void retireFramebuffers();
  void retireSmooth();
  bool prepareRates(const Foveation& foveation);

  struct RateImage {
    GpuImage image;
    VkOffset2D centre{};
    uint64_t version = 0;
  };
  std::vector<RateImage> rates_[2];
  GpuImage pattern_;
  uint64_t patternVersion_ = 0;

  GpuContext* gpu_ = nullptr;
  const XrContext* xr_ = nullptr;
  uint64_t version_ = 0;  // of the eye targets the framebuffers were made for
  bool foveated_ = false;
  struct Set {
    VkRenderPass main = VK_NULL_HANDLE;
    VkRenderPass plain = VK_NULL_HANDLE;  // foveated images without their map
    std::vector<VkFramebuffer> framebuffers[2];  // per eye, by swapchain image
    std::vector<VkFramebuffer> plainFramebuffers[2];
  } sets_[2];  // without and with depth
  VkRenderPass surround_ = VK_NULL_HANDLE;  // compatible with the foveated colour-only pass
  GpuImage depth_;  // transient, shared by both eyes and all frame slots
  enum class Images { Unused, Ready, Failed };
  Images depthState_ = Images::Unused;
  VkRenderPass smoothPass_ = VK_NULL_HANDLE;
  GpuImage smoothColour_, smoothDepth_;  // shared like depth_
  VkFramebuffer smoothFramebuffer_ = VK_NULL_HANDLE;
  Images smoothState_ = Images::Unused;
};
