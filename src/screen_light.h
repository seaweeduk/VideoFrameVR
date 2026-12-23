// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_state.h"
#include "gpu_context.h"
#include "texture.h"
#include "xmath.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <vector>

class Pipelines;

// The flat screen's light on the near floor's tiles in SteamVR's theatre
// look (aurora.h), made as SteamVR makes it (its DrawLTCQuadLighting):
//  - the picture, captured flat at kSize x kSize texels, and blurred down
//    to 4 x 4 (shaders/light_blur.frag), when what the screen shows changes;
//  - from it, the light on the floor (shaders/ltc_light.frag): a diffuse map
//    on SteamVR's grid of 512 x 512 texels over 20 m around the screen, of
//    which only the part under the tiles is made, again when the picture,
//    the screen or the floor moves; and each eye's specular map, a texel per
//    tile, every frame drawn (aurora.frag reads them, screen_light.glsl);
//  - the blurred picture's 64 x 64 level, copied back for RoomColour.
// SceneRenderer records it before the eye passes, drawing the picture into
// the capture pass between beginCapture() and endCapture(). Nothing is made
// before it is first needed, and nothing runs while the screen lights no
// floor.
class ScreenLight {
 public:
  // Half SteamVR's 512: the floor reads the last levels, the readback the
  // 64 x 64 one, and a smaller capture reads less of the picture.
  static constexpr uint32_t kSize = 256;
  static constexpr uint32_t kLevels = 7;          // 256 down to 4
  static constexpr uint32_t kReadbackLevel = 2;   // 64 x 64
  // screen_light.glsl's layout.
  static constexpr uint32_t kDiffuseSize = 192;
  static constexpr uint32_t kSpecularSize = 139;
  static constexpr uint32_t kWholeDiffuse = 512;  // SteamVR's map, over kDiffuseSpan metres
  static constexpr double kDiffuseSpan = 20.0;

  // The screen as a light: its top edge's and bottom edge's corners, left
  // to right in the floor's coordinates; one section, or three of a curved screen.
  struct Screen {
    Vec3 top[4], bottom[4];
    int sections = 1;
  };
  // The 64 x 64 copy of the blurred picture: RGBA8 texels (BGRA if bgr),
  // rows top first. serial: which copy, 0 none yet.
  struct Readback {
    uint64_t serial = 0;
    const uint8_t* pixels = nullptr;
    size_t stride = 0;
    bool bgr = false;
  };

  ~ScreenLight();
  // plainPass, format: the eye pass without a density map and its images'
  // format (the capture is drawn with the eye passes' pipelines).
  void init(GpuContext& gpu, const Pipelines& pipelines, VkRenderPass plainPass, VkFormat format);

  // Reads the newest copy the GPU has finished, if it is newer than the
  // last one read, as SteamVR does at every refresh: at every loop, and
  // before anything is recorded in a frame slot (whose copy is then
  // finished). Frames that are not drawn (frame_reuse.h) do not delay it.
  void collect();
  // Whether the picture must be captured again: `look` (what makes what
  // the screen shows) differs from the last capture's. True: the capture
  // pass has begun; draw the picture over all of it as captureEye() sees
  // it, then endCapture().
  bool beginCapture(const GpuContext::FrameSlot& slot, const void* look, size_t bytes);
  void endCapture(const GpuContext::FrameSlot& slot);
  // The eye to capture a screen `width` x `height` metres, `distance`
  // away, with: at the screen's anchor looking at its middle, seeing just
  // the screen.
  static EyeMatrices captureEye(float width, float height, float distance);
  // The maps for this frame, from the last capture (none yet: nothing).
  // The screen and both eye positions are in the floor's coordinates.
  void drawMaps(VkCommandBuffer cmd, const Screen& screen,
                const Vec3* eyes, int eyeCount);
  // The screen lights no floor this frame.
  void off();

  // The maps (screen_light.glsl), if they hold this frame's light.
  const Texture* maps() const { return lit_ ? &atlas_ : nullptr; }
  // Where the diffuse map's part starts: its first texel's corner, local x, z.
  const float* diffuseCorner() const { return corner_; }
  const Readback& readback() const { return readback_; }
  // What became of the frame recorded last; `value`: its submission's on
  // the frame timeline.
  void submitted(uint64_t value);
  void abandoned();

 private:
  // The images and pipelines: not made yet; made, the maps still to be
  // cleared and the tables copied in; that recorded in the frame being
  // recorded; done; or failed to be made.
  enum class State { Empty, Made, Starting, Ready, Failed };
  // A frame slot's copy of the readback level: none, in the frame being
  // recorded, on the GPU until the slot comes back.
  enum class Copy { None, Recording, Pending };
  bool create();
  bool createImages();
  bool createPipelines();
  bool stageTables();
  void start(VkCommandBuffer cmd);
  void blur(VkCommandBuffer cmd);
  void copyReadback(const GpuContext::FrameSlot& slot);

  GpuContext* gpu_ = nullptr;
  const Pipelines* pipelines_ = nullptr;
  VkRenderPass plainPass_ = VK_NULL_HANDLE;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  State state_ = State::Empty;
  // The picture's blur chain (SteamVR's ping) and the across passes' images
  // (pong), with a view and framebuffer per level.
  GpuImage chain_, across_, atlasImage_, tablesImage_;
  Texture picture_, atlas_, tables_;
  std::vector<Texture> chainLevels_, acrossLevels_;
  std::vector<VkImageView> views_;
  std::vector<VkFramebuffer> chainTargets_, acrossTargets_;
  VkFramebuffer atlasTarget_ = VK_NULL_HANDLE;
  VkRenderPass blurPass_ = VK_NULL_HANDLE, mapPass_ = VK_NULL_HANDLE;
  VkPipeline blurPipeline_ = VK_NULL_HANDLE, lightPipeline_ = VK_NULL_HANDLE;
  GpuBuffer tablesStaging_;
  GpuBuffer copies_[GpuContext::kFramesInFlight];
  Copy copy_[GpuContext::kFramesInFlight] = {};
  uint64_t copied_[GpuContext::kFramesInFlight] = {};  // a pending copy's submission
  std::vector<uint8_t> pixels_;
  Readback readback_;

  // What the last capture shows (empty: none), and how many there were.
  std::vector<uint8_t> look_;
  uint64_t captures_ = 0;
  // What the diffuse map was last made from.
  std::vector<uint8_t> diffuseMadeFrom_;
  bool lit_ = false;
  float corner_[2] = {0, 0};
};
