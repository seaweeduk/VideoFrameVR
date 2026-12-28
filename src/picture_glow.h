// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"
#include "image_readback.h"
#include "texture.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <vector>

class Pipelines;

// The picture's light in Afterglow (afterglow.h), made on the GPU:
//  - when what the screen shows changes, the picture is captured flat at
//    kCaptureSize² texels, and the capture copied back for the horizon's
//    colours (HorizonColour), without waiting for it;
//  - in each drawn frame until it has settled, the glow steps toward the
//    capture, averaged down to kGlowSize², by how long it was since the
//    last step (shaders/glow_ease.frag), into the other of two images,
//    whose smaller levels are then filtered down from it
//    (shaders/glow_down.frag). Its last step goes all the way. The eye
//    passes read the glow (shaders/afterglow_light.frag), at the light's
//    strength: 0 until the first capture of a picture, then coming in over
//    1 s from when it first showed, so a file slow to show its first
//    picture is not lit before it;
//  - when the glow or the screen's place has changed, the screen's light on
//    the floor, the same for both eyes (shaders/afterglow_pool.frag).
// That is five passes for each new picture, and none once it has settled.
// Baked rooms capture at lower resolution, for RoomLights.
// SceneRenderer records it before the eye passes, drawing the picture into
// the capture pass between beginCapture() and endCapture(). Nothing is made
// before it is first needed.
class PictureGlow {
 public:
  static constexpr uint32_t kCaptureSize = 128;
  // Eight averages need less detail than the glow. Sampling each changed
  // picture at 120 Hz still copies fewer texels/s than 128 x 128 at 12 Hz.
  static constexpr uint32_t kRoomSize = 40;
  static_assert(kRoomSize < kCaptureSize && kRoomSize % 4 == 0, "room capture must fit and split into quarters");
  static constexpr uint32_t kGlowSize = 32;
  static constexpr uint32_t kGlowLevels = 3;  // 32 down to 8
  // The floor light's texels: the corners of afterglow_light.glsl's pool,
  // kPoolAcross + 1 by kPoolOut + 1.
  static constexpr uint32_t kFloorWidth = 29, kFloorHeight = 21;

  ~PictureGlow();
  // plainPass, format: the eye pass without a density map and its images'
  // format (the capture is drawn with the eye passes' pipelines).
  void init(GpuContext& gpu, const Pipelines& pipelines, VkRenderPass plainPass, VkFormat format);

  // Whether the picture must be captured again: `look` (what makes what
  // the screen shows) differs from the last capture's. True: the capture
  // pass has begun; draw the picture over all of it as
  // ScreenLight::captureEye() sees it, then endCapture().
  bool beginCapture(const GpuContext::FrameSlot& slot, const void* look, size_t bytes, uint32_t size);
  // `now`: seconds. `shownSince`: when the picture first showed, from which
  // its light comes in.
  void endCapture(const GpuContext::FrameSlot& slot, double now, double shownSince);
  // Reads the newest copy of the capture the GPU has finished (each loop).
  void collect() { readback_.collect(); }
  ImageReadback::Pixels readback(uint32_t size) const {
    return size == readback_.size() ? readback_.pixels() : ImageReadback::Pixels{};
  }
  // The glow a step toward the last capture, at `now` seconds, unless it
  // is there.
  void ease(VkCommandBuffer cmd, double now);
  // The screen's light on the floor for the glow as it is now and
  // `screen`, afterglow_light.glsl's draw block (pushed at `offset`):
  // drawn again if either has changed since it was. After ease().
  void lightFloor(VkCommandBuffer cmd, uint32_t offset, const void* screen, size_t bytes);
  // No flat picture to light: the glow, what its capture showed and its
  // copies are forgotten, so that the next picture's first glow and
  // horizon are its own capture's, not this one's colours.
  void forget();

  // The glow's levels for the eye passes; none before the first capture.
  const Texture* glow() const;
  // The screen's light on the floor (lightFloor); none before the first.
  const Texture* floorLight() const { return glow() && !floorFor_.empty() ? &floor_ : nullptr; }
  // How strong the picture's light is at `now` seconds, 0 to 1.
  float light(double now) const;
  // What became of the frame recorded last; `value`: its submission's on
  // the frame timeline.
  void submitted(uint64_t value);
  void abandoned();

 private:
  // The images and pipelines: not made yet, made, or failed to be made.
  enum class State { Empty, Ready, Failed };
  // The glow: nothing captured yet, or forgotten; a first capture, not in
  // the glow yet; stepping toward the capture; there.
  enum class Glow { Dark, Captured, Easing, Settled };
  // Where the glow is, as of the frame being recorded; `current`: which
  // image holds it; `size`: the last capture's; `litAt`: the light's start.
  struct Progress {
    Glow glow = Glow::Dark;
    int current = 0;
    uint32_t size = 0;
    double easedAt = 0, capturedAt = 0, litAt = 0;
  };
  bool createCapture();
  bool createGlow();
  // The smaller levels' and the floor light's pipelines, which rooms do without.
  bool createAfterglow();
  bool createImages();
  // A view and a framebuffer of each of image's levels.
  bool createLevels(const GpuImage& image, VkRenderPass pass, std::vector<Texture>& levels,
                    std::vector<VkFramebuffer>& targets);
  // Glow `glow`'s level `level` from the one above it.
  void down(VkCommandBuffer cmd, int glow, uint32_t level);

  GpuContext* gpu_ = nullptr;
  const Pipelines* pipelines_ = nullptr;
  VkRenderPass plainPass_ = VK_NULL_HANDLE;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  State captureState_ = State::Empty, glowState_ = State::Empty;
  // The capture and the two glows, with a view and framebuffer per level.
  GpuImage captureImage_, glowImages_[2];
  Texture capture_, glows_[2];
  std::vector<Texture> glowLevels_[2];
  std::vector<VkFramebuffer> glowTargets_[2];
  GpuImage floorImage_;
  Texture floor_;
  VkFramebuffer captureTarget_ = VK_NULL_HANDLE, floorTarget_ = VK_NULL_HANDLE;
  VkRenderPass glowPass_ = VK_NULL_HANDLE;
  VkPipeline downPipeline_ = VK_NULL_HANDLE, easePipeline_ = VK_NULL_HANDLE, floorPipeline_ = VK_NULL_HANDLE;
  ImageReadback readback_;

  // What the last capture shows (empty: none).
  std::vector<uint8_t> look_;
  // The screen the floor's light was last worked out for (empty: for none,
  // or the glow has changed since).
  std::vector<uint8_t> floorFor_;
  Progress progress_, submitted_;
};
