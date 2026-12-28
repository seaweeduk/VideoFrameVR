// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "density_map.h"
#include "eye_state.h"
#include "foveation_level.h"
#include "gpu_context.h"
#include "tile_grid.h"
#include "user_presence.h"
#include "xmath.h"
#include "xr_controller_models.h"
#include "xr_input.h"

#include <vulkan/vulkan.h>
#include <openxr/openxr.h>

#include <chrono>
#include <csignal>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// One eye's swapchain image of this frame, acquired and waited for.
struct EyeImage {
  VkImage image = VK_NULL_HANDLE;
  uint32_t index = 0;  // in the eye's swapchain
  VkRect2D area{};  // what is drawn and submitted: the size in use, at the origin
  // Foveated eye images: the density map drawn with (none while foveation
  // is off), and where its sharp area is moved to, in pixels
  // (XrContext::setDensityOffset).
  VkImageView densityMap = VK_NULL_HANDLE;
  VkOffset2D densityOffset{};
  bool useRate = false;  // EyeTargets supplies the shading rate attachment
  VkOffset2D rateCentre{};  // snapped centre in eye pixels
};

// The eye images of a frame (XrContext::acquireEyes), until releaseEyes().
struct EyeFrame {
  static constexpr int kMaxEyes = 2;
  int count = 0;
  EyeImage eyes[kMaxEyes];
};

// Owns the OpenXR instance, session, swapchains and reference spaces, and the
// Vulkan instance and device, made through the runtime (GpuContext uses them).
//
// SteamVR on Linux only composites Vulkan images reliably, so the session uses
// Vulkan.
class XrContext {
 public:
  ~XrContext();

  // Diagnostic (--fixed-view): the eyes are located and submitted relative to
  // the head, so the scene stays in front of the view wherever the headset
  // points; headPose() is then the origin, looking along -Z. Set before init().
  void setHeadLocked(bool locked) { headLocked_ = locked; }

  // Before init(): log refresh rates at session start; optionally request Hz
  // for this run (-1: query only, 0: no preference).
  void setRefreshRateDiagnostic(float hz = -1) { refreshDiagnostic_ = true; refreshRequest_ = hz; }

  // Starts OpenXR and makes the Vulkan device with what `gpu` asks for, up to
  // the eye images, which createEyeImages() makes once their size is chosen.
  // Foveation is enabled only if the runtime and the GPU offer all of it.
  // Waits for the headset until `quit` is set, by a signal.
  bool init(const GpuRequirements& gpu, const volatile std::sig_atomic_t& quit);
  // The Vulkan device and what it was made with.
  const GpuDevice& gpuDevice() const { return gpu_; }
  // The runtime's recommended eye image size (of the first eye).
  int recommendedEyeWidth() const;
  int recommendedEyeHeight() const;
  // The eye images, at videoScale times baseWidth × baseHeight per eye
  // (0 × 0: the runtime's recommended size). They keep their shape and are
  // lowered to fit the runtime's maximum and the GPU's limits. Sizes up to
  // capScale are drawn in images of that scale (requestEyeScale). `gpu`
  // retires what a size change replaces.
  bool createEyeImages(GpuContext& gpu, int baseWidth, int baseHeight, float videoScale, float capScale);
  // A new eye size, as a scale like createEyeImages', from the next
  // updateEyeSize() on (docs/vulkan-renderer.md, 5.5): at once where the
  // images hold it, drawn in a rectangle at their origin; otherwise once a
  // worker thread has made images of that size (or, coming back from above
  // the cap, of the cap's), the old size drawn meanwhile.
  void requestEyeScale(float scale);
  // The scale asked for, lowered to what fits the runtime and the GPU.
  float requestedEyeScale() const { return requestedScale_; }
  // Between frames (no image acquired, no frame being recorded): applies
  // what can be of the size asked for. True if the size in use or the
  // images changed; their density maps then need drawing again
  // (drawDensityMaps).
  bool updateEyeSize();
  // Bumped whenever the eye images, the size in use or the density maps
  // change: eye framebuffers made before are stale (EyeTargets).
  uint64_t eyeTargetsVersion() const { return targetsVersion_; }
  // The eye images' format (sRGB: shaders output linear colour) and, per
  // eye, the size in use, the images' own size and a view of each image.
  VkFormat eyeFormat() const { return static_cast<VkFormat>(swapchainFormat_); }
  int eyeWidth(int eye) const { return swapchains_[eye].width; }
  int eyeHeight(int eye) const { return swapchains_[eye].height; }
  int eyeImageWidth(int eye) const { return swapchains_[eye].imageWidth; }
  int eyeImageHeight(int eye) const { return swapchains_[eye].imageHeight; }
  const std::vector<VkImageView>& eyeViews(int eye) const { return swapchains_[eye].views; }

  // Foveation (docs/vulkan-renderer.md, 5): tracked profiles with either
  // density maps or the app's shading rate attachments.
  bool foveated() const { return foveated_; }
  // True for app-controlled maps with known bins, including shading rate attachments.
  bool appDensityMaps() const { return appMaps_; }
  // Between frames. A change of attachment footprint needs new app maps.
  bool setEyeDepth(bool depth);
  TileGrid tileGrid(VkExtent2D size) const {
    return eyePassTileGrid(gpu_.caps, size.width, size.height, eyeDepth_);
  }
  // The bins of eye 0's pass, where known.
  const TileGrid& tileGrid() const { return tileGrid_; }
  // The views drawn with, by swapchain image.
  const std::vector<VkImageView>& densityMapViews(int eye) const {
    return appMaps_ ? swapchains_[eye].appMap.views : swapchains_[eye].densityViews;
  }
  // App maps: new ones for the size in use, which `draw` draws for each eye,
  // used from the next frame on; the old ones are retired. Between frames,
  // as updateEyeSize(). With rate attachments, `draw` receives empty pixels
  // to compute the same layout without writing a density map.
  bool drawDensityMaps(const std::function<void(int eye, const DensityMapPixels&)>& draw);
  // Both eyes to `level`'s profile, from the next frame on. On a failure
  // both keep the one they had (or go unfoveated if even that fails);
  // foveationLevel() is what they have. With app maps the profile only
  // keeps the runtime's eye-tracked centres coming: it stays High.
  bool setFoveationLevel(FoveationLevel level);
  FoveationLevel foveationLevel() const { return foveationLevel_; }
  // Asks the runtime for the latest pattern of the profile in use
  // (xrUpdateSwapchainFB), right before foveationCentres().
  bool refreshFoveation();
  // Each eye's foveation centre in NDC (+y down), as the runtime reports it
  // (XR_META_foveation_eye_tracked); valid: its gaze data is current.
  bool foveationCentres(float centres[2][2], bool& valid);
  // Where eye `eye`'s sharp area goes in the next acquired image, in pixels
  // from where the density map has it.
  void setDensityOffset(int eye, VkOffset2D offset) { swapchains_[eye].densityOffset = offset; }
  void setRateCentre(int eye, VkOffset2D centre) { swapchains_[eye].rateCentre = centre; }
  // Whether the next acquired images are drawn with their density maps;
  // without (foveation Off), in a pass that has none (EyeTargets).
  void useDensityMaps(bool use) { useDensityMaps_ = use; }

  // Handles session state changes. Sets quit when the runtime wants us to exit.
  void pollEvents(bool& quit);
  bool isRunning() const { return running_; }
  // Rendering can continue underneath the runtime's dashboard without input focus.
  bool isFocused() const { return sessionState_ == XR_SESSION_STATE_FOCUSED; }
  bool isVisible() const {
    return sessionState_ == XR_SESSION_STATE_VISIBLE || sessionState_ == XR_SESSION_STATE_FOCUSED;
  }
  // Whether someone wears the headset (XR_EXT_user_presence).
  Presence userPresence() const { return userPresence_; }
  // The session or instance was lost, or the runtime hung: the app stops.
  bool failed() const { return failed_; }

  // Waits for and begins the next frame. Returns true if the eyes should be drawn.
  bool beginFrame();
  // Between frames, while the last frame's eye images are held
  // (draw_ahead.h): locates the eyes for the next frame, a display period
  // after the last one, to draw its eye images before it begins. Returns
  // that display time in seconds, or none if they cannot be drawn ahead.
  std::optional<double> locateAhead();
  // After locateAhead(): the eyes `periods` further along their motion since
  // the `previous` refresh, to draw and to submit.
  void advanceViews(const EyeMatrices* previous, float periods);
  bool drawingAhead() const { return frame_ == Frame::Ahead; }
  // After locateAhead(): gives the images back to the runtime, as the ones
  // the next frame can show (canShowAgain()) if `drawn` (submitted).
  void finishAhead(bool drawn);
  // After locateAhead(), with nothing drawn: back between frames.
  void cancelAhead();
  // Acquires and waits for both eye images, as late as possible before
  // drawing them; nullptr if they cannot be had (the frame then ends
  // without them).
  const EyeFrame* acquireEyes();
  // Gives the images back to the runtime, once all GPU work on them is
  // submitted on the queue.
  void releaseEyes();
  // Ends the frame begun, with the eyes if `drawn` (released after a
  // successful submission), else without any layer.
  void endFrame(bool drawn);
  // Whether the runtime still holds the eye images of the frame before, to
  // show again: that frame ended with them, and nothing replaced or acquired
  // them since.
  bool canShowAgain() const;
  // Ends the frame begun with the eye images of the frame before, as they
  // were drawn (their poses, fields of view and areas): the runtime
  // reprojects them to where the head is now. Only while canShowAgain().
  void endFrameShownAgain();

  // Native passthrough: the eye images' alpha blends them over the camera
  // (XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND), if the runtime offers it.
  bool alphaBlendSupported() const { return alphaBlend_; }
  // For the next endFrame(); only while alphaBlendSupported().
  void setAlphaBlend(bool on) { useAlphaBlend_ = on && alphaBlend_; }

  int eyeCount() const { return static_cast<int>(eyes_.size()); }
  const EyeMatrices& eye(int i) const { return eyes_[i]; }
  // Eye image pixels per degree straight ahead, across or (vertical) up.
  float eyePixelsPerDegree(int i, bool vertical) const;

  // Head pose in the local reference space for the frame begun. Position uses
  // the current stereo midpoint; orientation prefers VIEW over the eye average.
  // Each component falls back independently when its preferred source is invalid.
  bool headPose(Vec3& position, Quat& orientation) const;
  // The current frame's predicted display time, in seconds.
  double displayTime() const { return frameState_.predictedDisplayTime * 1e-9; }
  // The runtime's frame period in seconds, 0 before the first frame.
  double displayPeriod() const { return frameState_.predictedDisplayPeriod * 1e-9; }
  // Where the room's floor is, located again by beginFrame() after the
  // runtime moves its spaces (a recenter).
  const FloorPose& floor() const { return floor_; }
  // How often floor() has been located again since it was first: each
  // time follows a move of the runtime's spaces.
  unsigned floorMoves() const { return floorMoves_; }

  // Controller and eye input, updated by beginFrame().
  XrInput& input() { return input_; }
  // The controllers' models, updated by beginFrame() while they are wanted.
  XrControllerModels& controllerModels() { return controllerModels_; }

 private:
  // The app's density map, host-written, linear, for all of an eye's images.
  struct AppMap {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool coherent = true;
    DensityMapPixels pixels;
    std::vector<VkImageView> views;  // `view` once per swapchain image
  };
  struct Swapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    int width = 0, height = 0;            // in use
    int imageWidth = 0, imageHeight = 0;  // of the images
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkImageView> densityViews;  // foveated: of each image's density map
    VkExtent2D densitySize{};
    AppMap appMap;
    VkOffset2D densityOffset{};
    VkOffset2D rateCentre{};
    VkRect2D area{};
    // This frame's image, by its index: acquired, then waited for (Ready to
    // draw). One whose wait failed stays acquired into the next frame, which
    // waits for it again.
    struct Released {};
    struct Acquired {
      uint32_t index = 0;
    };
    struct Ready {
      uint32_t index = 0;
    };
    std::variant<Released, Acquired, Ready> image;
  };

  VkExtent2D densityMapSize(int eye) const {
    return appMaps_ ? swapchains_[eye].appMap.pixels.size : swapchains_[eye].densitySize;
  }
  bool queryViewConfiguration();
  void queryBlendModes();
  // Records a lost session or instance (failed()).
  bool checkFrame(XrResult result, const char* what);
  // Locates views_ and eyes_ at `time`; false if not every eye is.
  bool locateViews(XrTime time);
  // projViews_ from views_ and the images' areas.
  void setLayerViews();
  // xrEndFrame for the frame begun: with projViews_ as its layer, or none.
  void submitFrame(bool layerReady);
  // The largest scale up to `scale` whose images fit the runtime and the GPU.
  float fittingScale(float scale, int baseWidth, int baseHeight, bool& runtimeLimited) const;
  bool createSwapchain(int width, int height, bool foveated, Swapchain& out) const;
  void destroySwapchain(Swapchain& sc) const;
  // After their last use on the GPU: their views and maps at once, the
  // swapchains on a worker thread.
  void retireSwapchains(std::vector<Swapchain> old);
  void destroyAppMap(AppMap& map) const;
  bool createAppDensityMap(const Swapchain& sc, AppMap& out);
  // Whether images made at scale `images` hold the size at `size`, on every eye.
  bool holds(float images, float size) const;
  // The images' scale for a request, given the images' scale now.
  float imageScaleFor(float request, float images) const;
  // Makes images of `scale` on a worker thread (making_).
  void startMakingImages(float scale);
  // Sets the size in use to `scale` of the base, on every eye, within the
  // images; true if it changed.
  bool useScale(float scale);
  bool createFoveationProfiles();
  bool applyFoveationProfile(XrSwapchain swapchain, XrFoveationProfileFB profile) const;
  void logFieldOfView();
  void diagnoseRefreshRate();
  bool check(XrResult result, const char* what) const;
  void createFloorSpace();
  void locateFloor();

  XrInstance instance_ = XR_NULL_HANDLE;
  XrSystemId systemId_ = XR_NULL_SYSTEM_ID;
  XrSession session_ = XR_NULL_HANDLE;
  XrSpace localSpace_ = XR_NULL_HANDLE;
  XrSpace viewSpace_ = XR_NULL_HANDLE;
  // The runtime's standing space (STAGE, else LOCAL_FLOOR), if it has one;
  // floorPending_ until it has been located since it last moved
  // (floorSettles_: when that move is done); floorLocated_ once it has
  // been located at all.
  XrSpace floorSpace_ = XR_NULL_HANDLE;
  FloorPose floor_;
  bool floorPending_ = true;
  XrTime floorSettles_ = 0;
  bool floorLocated_ = false;
  unsigned floorMoves_ = 0;
  bool presenceExtension_ = false;  // XR_EXT_user_presence enabled
  Presence userPresence_ = Presence::Unknown;
  XrFrameState frameState_{XR_TYPE_FRAME_STATE};
  XrSessionState sessionState_ = XR_SESSION_STATE_UNKNOWN;
  XrInput input_{sessionState_};
  XrControllerModels controllerModels_;
  bool running_ = false;
  bool failed_ = false;
  // Native SteamVR launch only: one dismissal before first focus, never
  // rearmed. It waits for the first frame shown with the scene, and then for
  // the session to be visible; the worker hiding it is waited for at the end.
  // First focus, or the session ending, makes it not needed.
  struct NotNeeded {};
  struct WaitingForFirstScene {};
  struct FirstSceneShown {};
  struct Hiding {
    std::future<void> worker;
  };
  std::variant<NotNeeded, WaitingForFirstScene, FirstSceneShown, Hiding> launchDashboard_;
  bool layerHeld_ = false;  // the last frame ended with the eyes, still the swapchains' newest
  // From beginFrame() to the frame's end: begun, then its eyes located and
  // to be drawn. Ahead: from locateAhead() to finishAhead() or cancelAhead(),
  // between frames.
  enum class Frame { None, Begun, Located, Ahead };
  Frame frame_ = Frame::None;
  XrViewStateFlags viewStateFlags_ = 0;  // current locate only, even if partly valid
  bool alphaBlend_ = false, useAlphaBlend_ = false;
  bool headLocked_ = false;
  bool refreshDiagnostic_ = false, refreshExtension_ = false;
  float refreshRequest_ = -1;
  // Foveation: the runtime's extensions are enabled, the eye images support
  // foveation, the profiles by FoveationLevel.
  bool foveated_ = false;
  XrFoveationProfileFB profiles_[5] = {};
  FoveationLevel foveationLevel_ = FoveationLevel::Off;
  bool useDensityMaps_ = true;
  bool preferAppMaps_ = false, appMaps_ = false;
  TileGrid tileGrid_;
  bool eyeDepth_ = false;
  PFN_xrCreateFoveationProfileFB createFoveationProfile_ = nullptr;
  PFN_xrDestroyFoveationProfileFB destroyFoveationProfile_ = nullptr;
  PFN_xrUpdateSwapchainFB updateSwapchain_ = nullptr;
  PFN_xrGetFoveationEyeTrackedStateMETA getFoveationState_ = nullptr;
  // Eye sizes, as scales of the base size: in use, of the images, asked for
  // (fitted), and the cap below which larger images are made at the cap.
  GpuContext* context_ = nullptr;
  int baseWidth_ = 0, baseHeight_ = 0;
  float activeScale_ = 1.0f, imageScale_ = 1.0f, requestedScale_ = 1.0f, capScale_ = 1.0f;
  uint64_t targetsVersion_ = 0;
  // Images of `scale` being made on a worker, and old ones being destroyed.
  struct Making {
    float scale = 0;
    std::chrono::steady_clock::time_point since;
    std::future<std::vector<Swapchain>> images;
  };
  std::optional<Making> making_;
  std::vector<std::future<void>> unmaking_;
  std::vector<XrViewConfigurationView> configViews_;
  int64_t swapchainFormat_ = 0;
  uint32_t imageLimit_ = 0;  // the GPU's largest image side

  GpuDevice gpu_;
  EyeFrame eyeFrame_;
  std::vector<Swapchain> swapchains_;
  std::vector<XrView> views_;
  std::vector<XrCompositionLayerProjectionView> projViews_;
  std::vector<EyeMatrices> eyes_;
  std::vector<XrFovf> loggedFov_;
};
