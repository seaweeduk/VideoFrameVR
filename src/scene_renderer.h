// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "aurora.h"
#include "controller_pass.h"
#include "direct_mipmaps.h"
#include "flat_screen.h"
#include "frame_scene.h"
#include "gpu_context.h"
#include "key_mask.h"
#include "picture_glow.h"
#include "pipelines.h"
#include "room_cache.h"
#include "room_occlusion.h"
#include "scene_geometry.h"
#include "screen_light.h"
#include "texture.h"
#include "video_format.h"
#include "view_light.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <vector>

class DirectVideo;
class EyeTargets;
class FrameParticipant;
class GlInterop;
class MirrorWindow;
class Uploader;
struct EyeFrame;
struct EyeMatrices;
class XrContext;

// shaders/panel.glsl, PanelDraw.
enum PanelFlag : uint32_t {
  kPanelCurved = 1,
  // The pointed pipeline's (Pipelines::kPanelPointed). Bits 3..7: how far
  // its stars show (of 31), 8..15: the hover's highlight, 16..23 its shadow,
  // 24..31 how far its ink turns white.
  kPanelHoverPressed = 1u << 1,
  kPanelHoverRing = 1u << 2,
};
struct PanelPush {
  float model[3][4];  // rows
  float uv[4];        // u0, u1, v0, v1
  float arc[4];       // curved: angle left and right, height top and bottom
  float hover[4];
  float shape[4];  // radius, pixel scale, hover corner radius, fade (kPanelFaded) or stars (kPanelStars)
  float opacity;
  uint32_t hoverFill;  // sRGB red, green, blue and alpha, low byte first
  uint32_t flags;
  float lodBias;
  float hoverClip[4];  // x0, y0, x1, y1
};
static_assert(sizeof(PanelPush) == 144 && offsetof(PanelPush, flags) == 120,
              "PanelPush must match shaders/panel.glsl");
static_assert(kDrawPushOffset + sizeof(PanelPush) <= kPushConstantBytes, "push constants");

// shaders/pointer.glsl, PointerDraw.
enum PointerFlag : uint32_t {
  kPointerDot = 1,
  kPointerBeam = 2,
  kPointerRing = 4,
  kPointerStar = 8,
  kPointerTreehouse = 16,
};
struct PointerPush {
  using vec4 = float[4];
  using uvec4 = uint32_t[4];
#include "../shaders/abi/pointer_draw.inc"
};
static_assert(sizeof(PointerPush) == 96 && offsetof(PointerPush, mode) == 80,
              "PointerPush must match shaders/pointer.glsl");

// shaders/preview.glsl, PreviewDraw.
enum PreviewFlag : uint32_t {
  kPreviewFlip = 1,
  kPreviewSurround = 2,
};
struct PreviewPush {
  float model[3][4];  // rows
  float picture[4];   // the eye's part: scale xy, offset xy
  float view[4];      // curved: x radius, y half angle; z fisheye field of view, w opacity
  uint32_t mode[4];   // x projection (surround), y flags
};
static_assert(sizeof(PreviewPush) == 96 && offsetof(PreviewPush, mode) == 80,
              "PreviewPush must match shaders/preview.glsl");

// Records the frame's eye passes into a frame slot's command buffer, with
// GPU timestamps around their parts (docs/vulkan-renderer.md, 2.9). It
// neither submits nor touches the XR frame: main.cpp does, once.
class SceneRenderer {
 public:
  // Timestamps written per frame, in this order.
  enum Timestamp : uint32_t {
    kStart, kUploaded, kKeyMaskDone, kLightDone, kEye0Done, kEye1Done, kEnd, kCount
  };
  static_assert(kCount <= GpuContext::kTimestamps, "too many timestamps");

  // Milliseconds of GPU time of a finished frame.
  struct GpuTimes {
    double upload = 0;  // canvas copies and shared image acquires
    double keyMask = 0;  // the colour key's mask passes
    double light = 0;    // the screen's light on the floor (ScreenLight)
    double eye[2] = {};
    double mirror = 0;  // shared image releases and the desktop mirror's copy
    double frame = 0;   // all of it
  };

  SceneRenderer() = default;
  SceneRenderer(const SceneRenderer&) = delete;
  SceneRenderer& operator=(const SceneRenderer&) = delete;
  ~SceneRenderer();

  // Makes the pipelines and renders the sky (startup work on the GPU).
  bool init(GpuContext& gpu, GlInterop& interop, Uploader& uploader, EyeTargets& targets,
            Environments initial, bool intro);
  void dropIntro() { pipelines_.dropIntro(); }
  Environments updateRooms(Environments wanted) { return rooms_.update(wanted); }
  // --xr-test: the eyes are cleared to a slow pulse instead (left reddish,
  // right bluish), whatever the scene.
  void setTestPattern(bool on) { testPattern_ = on; }
  // --menu-sharpness: a mip level bias for the menu's panels (negative is sharper).
  void setMenuLodBias(float bias) { menuLodBias_ = bias; }
  // The desktop mirror: the left eye is copied into it after the eye
  // passes, when it has an image for the frame.
  void setMirror(MirrorWindow* mirror) { mirror_ = mirror; }
  // Frame: decoded frames sampled from their planes (Texture::yuv), Q10C
  // and Q08C ones by the pipelines for them, made here.
  void setDirectVideo(DirectVideo* direct);

  // Records the frame; `matrices`: the eyes' (XrContext::eye), `time`:
  // seconds, for the test pattern. Adds what the submission waits for.
  // False if the scene's picture could not be used in this frame (GL still
  // draws into it, or a decoded frame is not ready): recorded without it.
  bool record(GpuContext::FrameSlot& slot, const EyeFrame& eyes, const EyeMatrices* matrices,
              const FrameScene& scene, double time, std::vector<SemaphoreWait>& waits);
  // The frame recorded last was submitted as frame timeline value `value`
  // (GpuContext::submit), or was not.
  void frameSubmitted(uint64_t value);
  void frameAbandoned();
  // The screen light's latest copy of the blurred picture the GPU has
  // finished, for RoomColour (each loop, drawn or not).
  const ImageReadback::Pixels& screenLightReadback() {
    screenLight_.collect();
    return screenLight_.readback();
  }
  // No pixels on switching environments until the first copy at the
  // size HorizonColour or RoomLights expects.
  ImageReadback::Pixels pictureGlowReadback(uint32_t size) {
    glow_.collect();
    return glow_.readback(size);
  }
  // The times of the slot's last frame, once its slot is reused (never
  // waits); false if they are not there.
  bool readTimes(const GpuContext::FrameSlot& slot, GpuTimes& times);

 private:
  void timestamp(GpuContext::FrameSlot& slot, Timestamp t, VkPipelineStageFlagBits stage);
  bool createSky();
  bool createAuroraNoise();
  void drawRoom(VkCommandBuffer cmd, EyePass pass, const EyeMatrices& eye, int eyeIndex,
                const FrameScene& scene, const VkRect2D& hole, double time);
  void averageRoom(VkCommandBuffer cmd);  // of EyeTargets::Background::Smooth, into the eye
  // The draws' `plain`: recording a pass without a density map (EyeTargets),
  // which takes the pipelines made for it (Pipelines::get).
  // Both in `area` except `hole` (drawn over by an opaque screen).
  void drawSky(VkCommandBuffer cmd, bool plain, EyeData eye, const VkRect2D& area,
               const VkRect2D& hole);
  void drawAurora(VkCommandBuffer cmd, bool plain, const EyeData& eye, const AuroraScene& aurora,
                  const VkRect2D& area, const VkRect2D& hole);
  // Before the eye passes: the flat screen's light on SteamVR's look's floor
  // (ScreenLight), while it lights it.
  void recordScreenLight(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                         const EyeMatrices* matrices, const FrameScene& scene, const VideoDraw* video);
  // Before the eye passes: the picture's light in Afterglow (PictureGlow).
  void recordPictureGlow(const GpuContext::FrameSlot& slot, const FrameScene& scene, const VideoDraw* video);
  // Afterglow's sky, floor and stars in eye `index` of this frame's, and
  // then the picture's light, while there is any.
  void drawAfterglow(VkCommandBuffer cmd, bool plain, const EyeData& eye, const FrameScene& scene,
                     const EyeFrame& eyes, const EyeMatrices* matrices, int index, const VkRect2D& area,
                     const VkRect2D& hole);
  void drawAfterglowLight(VkCommandBuffer cmd, bool plain, const EyeData& eye, const FrameScene& scene,
                          const VideoDraw& video);
  // The colour key's mask (KeyMask) for the video's frame, if it has a
  // colour key and the mask does not hold this frame's yet where these
  // eyes (all of the frame's eye passes) can read it.
  void drawKeyMask(VkCommandBuffer cmd, const VideoDraw& video, ClearMode clear,
                   const EyeFrame& eyes, const EyeMatrices* matrices);
  // sharpen: the strength (VideoDraw::sharpen), 0 off.
  void drawVideo(VkCommandBuffer cmd, EyePass pass, EyeData eye, int index, const VideoDraw& video,
                 ClearMode clear, float sharpen, bool roomCapture = false);
  // A surround draw's own pipeline (a common mode's or the colour key's), if
  // it has one, and all HDR draws. Null selects a general SDR pipeline.
  VkPipeline surroundPipeline(const VideoDraw& video, Pipelines::SurroundSource source,
                              const EyeData& eye, const SurroundPush& p, float sharpen,
                              bool maskFirst, bool plain, bool hdr) const;
  void drawOverlays(VkCommandBuffer cmd, EyePass pass, const EyeData& eye,
                    const EyeMatrices& matrices, const std::vector<OverlayDraw>& items,
                    const FrameScene& scene);
  void drawPanel(VkCommandBuffer cmd, const PanelItem& panel);
  // Before the eye passes: the controllers' image (ControllerPass), in the
  // menu's light and the picture's (ViewLight). `video`: the picture, if any.
  void recordControllers(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                         const EyeMatrices* matrices, const FrameScene& scene, const VideoDraw* video,
                         double time);
  // ViewLight's view: the picture as the left eye sees it, and the panels
  // over it as what hides it.
  void drawViewLight(VkCommandBuffer cmd, const EyeMatrices& matrices, const FrameScene& scene,
                     const VideoDraw& video);
  // What ControllerPass drew for eye `index`, over its image.
  void drawControllers(VkCommandBuffer cmd, EyePass pass, const EyeData& eye, int index);
  // color: premultiplied, linear (FrameScene::pointer).
  void drawPointer(VkCommandBuffer cmd, const Quad& corners, uint32_t flags, const float color[4]);
  void drawPreview(VkCommandBuffer cmd, int eye, const PreviewItem& preview);
  void pushEye(VkCommandBuffer cmd, const EyeData& eye);
  template <typename T>
  void pushDraw(VkCommandBuffer cmd, const T& draw);

  GpuContext* gpu_ = nullptr;
  GlInterop* interop_ = nullptr;
  DirectVideo* direct_ = nullptr;
  // interop_ and direct_ (if any), in the order their frame calls are made.
  FrameParticipant* participants_[2] = {};
  Uploader* uploader_ = nullptr;
  EyeTargets* targets_ = nullptr;
  Pipelines pipelines_;
  DirectMipmaps mipmaps_;
  KeyMask keyMask_;
  ControllerPass controllers_;
  ViewLight viewLight_;
  ScreenLight screenLight_;
  PictureGlow glow_;
  // The last reflection in the boards while the house lights come back up.
  struct {
    const Texture* light = nullptr;
    float width = 0, height = 0;
  } deckReflection_;
  uint64_t unsharedMasks_ = 0;  // masks made of images without a publication to tell apart
  GpuImage skyImage_;
  Texture sky_;
  GpuImage auroraNoiseImage_;
  Texture auroraNoise_;
  RoomCache rooms_;
  RoomOcclusion roomOcclusion_[2];  // per eye
  bool testPattern_ = false;
  float menuLodBias_ = 0.0f;
  MirrorWindow* mirror_ = nullptr;
};

template <typename T>
void SceneRenderer::pushDraw(VkCommandBuffer cmd, const T& draw) {
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     kDrawPushOffset, sizeof(T), &draw);
}
