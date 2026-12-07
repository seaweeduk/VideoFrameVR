#pragma once

#include "afterglow.h"
#include "anti_shimmer.h"
#include "aurora.h"
#include "controller_pass.h"
#include "curved_panel.h"
#include "environment.h"
#include "flat_screen.h"
#include "foveation.h"
#include "gpu_context.h"
#include "key_mask.h"
#include "panel_hover.h"
#include "picture_glow.h"
#include "pipelines.h"
#include "screen_light.h"
#include "stereo_correction.h"
#include "texture.h"
#include "video_format.h"
#include "video_memory.h"
#include "view_light.h"
#include "xmath.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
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

// What the eye images are cleared to, and how passthrough is drawn.
enum class ClearMode {
  Dark,         // the empty scene
  KeyGreen,     // the room shows where a streamer keys green out (a PC set to it: Settings::keyGreen)
  Transparent,  // native passthrough: alpha blended over the camera (premultiplied)
};

// The video, a photo or the empty flat screen.
struct VideoDraw {
  const Texture* texture = nullptr;  // none yet: nothing is drawn in its place
  VideoFormat format;
  float frameAspect = 16.0f / 9.0f;  // the whole frame's width / height (both eyes, if stereo)
  ShownPart shown;                   // what of it the flat screen shows
  bool flip = false;
  ScreenPlacement screen;
  // Brightness, contrast, saturation -1..1: photos, and videos while
  // readsFrame(); else mpv or the decoded frame's YuvColor adjusts video.
  float adjust[3] = {0, 0, 0};
  bool tvGamma = false;  // mpv's image: VideoPlayer::tvGammaImage()
  bool photo = false;
  // The colour balance (ColourBalance::gains): red, green and blue gains on
  // the picture's light, minus 1 (0 = unchanged).
  float balance[3] = {0, 0, 0};
  int opacity = 100;  // percent, blended over the room (ClearMode::Transparent)
  bool mipmaps = true;          // trilinear through the mipmaps, else the full-size level
  AntiShimmer antiShimmer = AntiShimmer::Off;  // ... sampled over each pixel's footprint
  bool look = false;            // tone curve and vignette
  float sharpen = 0;            // sharpening strength (Settings::sharpen / 100), 0 = off
  SeeThrough seeThrough;        // with passthrough on: the packed mask or a keyed green screen
  KeySliders key;               // ... its key's softness, spill and shrink
  StereoCorrection correction;

  // A packed mask or a key is read from the frame (the surround, with
  // passthrough shown), or the key's colour is picked from it: it reads the frame as it came, and the picture
  // settings are applied to what is shown.
  bool readsFrame(ClearMode clear) const {
    return clear != ClearMode::Dark && format.projection != Projection::Flat &&
           (seeThrough.packedAlpha || seeThrough.greenKey > 0 || seeThrough.colourKey ||
            seeThrough.picking);
  }
};

// A canvas on a flat quad (text, markers) or on part of a cylinder (menus).
struct PanelItem {
  const Texture* texture = nullptr;  // premultiplied alpha
  Mat4 model;                        // flat: the unit quad (-0.5..0.5) into local space
  std::optional<CurvedPanel> curved;  // instead of model
  std::optional<PanelHover> hover;
  float opacity = 1;  // faded out toward 0
  float uv[4] = {0, 1, 0, 1};  // flat: the part of the texture shown, u0, u1, v0, v1
};
// The pointer's colour unless another is chosen (Settings::pointer), and the
// flat screen's corner handles', unlit (premultiplied, linear).
constexpr float kPointerOrange[4] = {1.0f, 0.25f, 0.0f, 1.0f};
// Laser-coloured quads: the flat screen's corner handles.
struct QuadsItem {
  std::vector<Quad> quads;
};
// The pointer's beam, facing each eye, and optional dot at the target.
struct LaserItem {
  Vec3 from, to, dot;
  float dotRadius = 0;  // per meter from the eye, so it looks the same size at any distance
  float opacity = 1;  // faded out toward 0
};
// The seek preview's frame (seek_preview.h): one eye's picture of a flat
// video; of a surround one the middle 16:9 of its front 180° as a 180°
// video stores it (fisheye unwarped, 360° cut to the front). Bent around a
// cylinder, it is the unit quad's x that runs round it.
struct PreviewItem {
  const Texture* texture = nullptr;  // the whole frame, both eyes if stereo
  Mat4 model;                        // the unit quad (-0.5..0.5) into local space
  // Curved: around the model's Y axis, -Z the middle, between -halfAngle and
  // +halfAngle (radians) at this radius (the model then scales only y).
  float radius = 0, halfAngle = 0;
  VideoFormat format;
  bool stereo = true;  // each eye its own picture of a 3D video, else both the left
  bool flip = false;
  float opacity = 1;  // faded out toward 0
};
using OverlayDraw = std::variant<PanelItem, QuadsItem, LaserItem, PreviewItem>;

// Everything one frame draws, built by main.cpp, recorded by SceneRenderer.
struct FrameScene {
  ClearMode clear = ClearMode::Dark;
  Environment environment = Environment::None;  // room-fixed, behind a flat screen
  FloorPose floor;  // origin and heading shared by the background draws
  AuroraScene aurora;  // Environment::SteamVr's
  AfterglowScene afterglow;  // Environment::Afterglow's
  std::optional<VideoDraw> video;
  // Over the video and part of its picture, fixed to the flat screen
  // (picture subtitles): FrameReuse compares their version with the picture's.
  // Drawn only with a video picture.
  std::vector<OverlayDraw> onPicture;
  std::vector<OverlayDraw> overlays;  // over the video, in drawing order
  // The controllers in the user's hands, over everything else (they are
  // nearer than any of it), in controllerLight.
  ControllerItem controllers[ControllerPass::kControllers];
  ControllerLight controllerLight;
  // The pointer's beam and dot and the screen's handles: linear, opaque (kPointerOrange).
  float pointer[4] = {kPointerOrange[0], kPointerOrange[1], kPointerOrange[2], 1.0f};
  bool showFoveation = false;
  FoveationDebug foveation[2];
};

// The eye's part of every draw's push constants (shaders/common.glsl, EyeData).
struct EyeData {
  float orientation[4];  // quaternion x, y, z, w
  float position[4];     // w = the eye's index
  float tangents[4];     // left, right, down, up
  float area[4];         // render area in pixels: x, y, width, height
  float stereo[4];       // this eye's part of a stereo frame: scale xy, offset xy
  float viewer[4];       // stereo correction: eye from head centre, w = focus distance
  float camera[4];       // ... its camera from the rig centre
};
static_assert(sizeof(EyeData) == 112, "EyeData must match shaders/common.glsl");
// Where the draw's block starts in the push constants, and their size.
constexpr uint32_t kDrawPushOffset = sizeof(EyeData);
constexpr uint32_t kPushConstantBytes = 256;

// Draw flags (shaders/video.glsl).
enum VideoFlag : uint32_t {
  kFlip = 1,
  kBaseLevel = 2,
  kLook = 4,
  kKeyGreen = 8,
  kAlphaOut = 16,
  kPackedAlpha = 32,
  kChromaKey = 64,
  kCorrect = 128,
  kYuv = 512,
  kTvGamma = 1024,
  kPhoto = 2048,
  kColourKey = 4096,
  kHlg = 8192,  // HDR: HLG signals, not PQ (video.glsl)
};

// shaders/surround.glsl, SurroundDraw.
struct SurroundPush {
  // xyz: columns of the rotation from local space into the picture's axes;
  // w: VideoDraw::balance
  float toPicture[3][4];
  float params[4];        // x fisheye field of view (radians), y zoom; zw Kr, Kb (kYuv)
  float adjust[4];  // w: sharpening strength
  float chroma[4];
  float alpha[4];    // zw: kYuv, the chroma lookup's offset
  uint32_t mode[4];  // x projection, y flags, z footprint taps (antiShimmerTaps), w opacity percent
  float yuv[4];      // kYuv: YuvColor::range, neutralRange while a mask or key is read
};
static_assert(sizeof(SurroundPush) == 144 && offsetof(SurroundPush, mode) == 112,
              "SurroundPush must match shaders/surround.glsl");
static_assert(kDrawPushOffset + sizeof(SurroundPush) <= kPushConstantBytes, "push constants");

// shaders/screen.glsl, ScreenDraw.
struct ScreenPush {
  float pose[3][4];  // rows of the screen's pose
  float size[4];     // width, height, distance, radius
  float color[4];    // rgb: without a picture its colour, with one VideoDraw::balance; a: opacity
  float adjust[4];  // w: sharpening strength
  uint32_t mode[4];  // y flags, z footprint taps (antiShimmerTaps)
  float yuv[4];      // kYuv: YuvColor
  float yuvMatrix[4];
};
static_assert(sizeof(ScreenPush) == 144 && offsetof(ScreenPush, mode) == 96,
              "ScreenPush must match shaders/screen.glsl");
static_assert(kDrawPushOffset + sizeof(ScreenPush) <= kPushConstantBytes, "push constants");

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
};
struct PointerPush {
  float corners[4][4];
  float color[4];
  uint32_t mode[4];  // x: PointerFlag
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
  bool init(GpuContext& gpu, GlInterop& interop, Uploader& uploader, EyeTargets& targets);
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
  const ScreenLight::Readback& screenLightReadback() {
    screenLight_.collect();
    return screenLight_.readback();
  }
  // The same of Afterglow's capture, for HorizonColour.
  const ImageReadback::Pixels& pictureGlowReadback() {
    glow_.collect();
    return glow_.readback();
  }
  // The times of the slot's last frame, once its slot is reused (never
  // waits); false if they are not there.
  bool readTimes(const GpuContext::FrameSlot& slot, GpuTimes& times);

 private:
  void timestamp(GpuContext::FrameSlot& slot, Timestamp t, VkPipelineStageFlagBits stage);
  bool createSky();
  bool createAuroraNoise();
  // Both in `area` except `hole` (drawn over by an opaque screen).
  void drawSky(VkCommandBuffer cmd, EyeData eye, const VkRect2D& area, const VkRect2D& hole);
  void drawAurora(VkCommandBuffer cmd, const EyeData& eye, const AuroraScene& aurora,
                  const VkRect2D& area, const VkRect2D& hole);
  // Before the eye passes: the flat screen's light on SteamVR's look's floor
  // (ScreenLight), while it lights it.
  void recordScreenLight(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                         const EyeMatrices* matrices, const FrameScene& scene, const VideoDraw* video);
  // Before the eye passes: the picture's light in Afterglow (PictureGlow).
  void recordPictureGlow(const GpuContext::FrameSlot& slot, const FrameScene& scene, const VideoDraw* video);
  // Afterglow's sky, floor and stars in eye `index` of this frame's, and
  // then the picture's light, while there is any.
  void drawAfterglow(VkCommandBuffer cmd, const EyeData& eye, const FrameScene& scene, const EyeFrame& eyes,
                     const EyeMatrices* matrices, int index, const VkRect2D& area, const VkRect2D& hole);
  void drawAfterglowLight(VkCommandBuffer cmd, const EyeData& eye, const FrameScene& scene,
                          const VideoDraw& video);
  // The colour key's mask (KeyMask) for the video's frame, if it has a
  // colour key and the mask does not hold this frame's yet where these
  // eyes (all of the frame's eye passes) can read it.
  void drawKeyMask(VkCommandBuffer cmd, const VideoDraw& video, ClearMode clear,
                   const EyeFrame& eyes, const EyeMatrices* matrices);
  // sharpen: the strength (VideoDraw::sharpen), 0 off.
  void drawVideo(VkCommandBuffer cmd, EyeData eye, int index, const VideoDraw& video,
                 ClearMode clear, float sharpen);
  // A surround draw's own pipeline (a common mode's or the colour key's), if
  // it has one; else VK_NULL_HANDLE, for a general one. p: its push constants.
  VkPipeline surroundPipeline(const VideoDraw& video, Pipelines::SurroundSource source,
                              const SurroundPush& p, float sharpen, bool maskFirst) const;
  // pointer: FrameScene::pointer.
  void drawOverlays(VkCommandBuffer cmd, const EyeData& eye, const EyeMatrices& matrices,
                    const std::vector<OverlayDraw>& items, const float pointer[4]);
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
  void drawControllers(VkCommandBuffer cmd, const EyeData& eye, int index);
  VkPipeline pipeline(Pipelines::Id id) const { return pipelines_.get(id, plainEye_); }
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
  KeyMask keyMask_;
  ControllerPass controllers_;
  ViewLight viewLight_;
  ScreenLight screenLight_;
  PictureGlow glow_;
  uint64_t unsharedMasks_ = 0;  // masks made of images without a publication to tell apart
  GpuImage skyImage_;
  Texture sky_;
  GpuImage auroraNoiseImage_;
  Texture auroraNoise_;
  bool testPattern_ = false;
  float menuLodBias_ = 0.0f;
  MirrorWindow* mirror_ = nullptr;
  bool plainEye_ = false;   // recording an eye pass without a density map (EyeTargets)
};

// An eye's push-constant data for this frame (the whole frame as its part).
EyeData eyeData(const EyeMatrices& eye, const VkRect2D& area, int index);
// This eye's part of a stereo frame (left: left or top half), as EyeData::stereo.
void stereoRect(StereoLayout stereo, int eye, float* rect);
// surround.frag's projection number for a surround format, and a fisheye's
// field of view. eyeAspect: one eye's picture, width / height.
int surroundProjection(const VideoFormat& format, float eyeAspect, float& fisheyeFov);
