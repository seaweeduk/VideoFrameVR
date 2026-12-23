// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"
#include "eye_state.h"
#include "xmath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

struct PictureLight {
  Vec3 direction, colour;
};
using PictureLights = std::array<PictureLight, 2>;

// The controllers' light is sampled every kLightSampleEvery seconds and
// eased toward the latest sample every frame, over about kLightEase, so it
// never changes in steps.
constexpr double kLightSampleEvery = 0.125;
constexpr double kLightEase = 0.15;
inline Vec3 easedToward(Vec3 from, Vec3 to, double seconds) {
  const float k = 1.0f - static_cast<float>(std::exp(-std::max(0.0, seconds) / kLightEase));
  return from + (to - from) * k;
}

// The picture as a light on the controllers. Every kLightSampleEvery,
// SceneRenderer draws a small view of the picture, with the panels in front
// of it, between begin() and end(). When that frame's slot comes back the
// view is averaged into two lights, one for each half of it: the lighting
// never waits for the GPU.
class ViewLight {
 public:
  // Enough pixels that the picture's average doesn't hang on which few of
  // its texels they hit.
  static constexpr VkRect2D area{{0, 0}, {48, 32}};

  ~ViewLight();
  // `pass`: the eye pass without a density map, for images of `format`.
  // The view's image is made when it is first wanted.
  void init(GpuContext& gpu, VkRenderPass pass, VkFormat format);
  // Each frame; `wanted`: a controller is drawn over a picture. True if a
  // view is due and its pass has begun: draw it, then end().
  bool begin(const GpuContext::FrameSlot& slot, double now, bool wanted);
  // `eye`: whose view was drawn.
  void end(VkCommandBuffer cmd, const EyeMatrices& eye);
  // What became of the frame a view was drawn in.
  void submitted() { if (state_ == State::Recording) state_ = State::Pending; }
  void abandoned() { if (state_ == State::Recording) state_ = State::Idle; }
  // As eased to the last begin().
  const PictureLights& lights() const { return shown_; }

 private:
  // The view: not made yet, free, being drawn this frame, on the GPU until
  // slot_ comes back, or it could not be made.
  enum class State { Empty, Idle, Recording, Pending, Failed };
  bool create();
  void read();
  void ease(double now);

  State state_ = State::Empty;
  GpuContext* gpu_ = nullptr;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  GpuImage image_;
  GpuBuffer pixels_;
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  int slot_ = 0;
  std::optional<double> nextSample_;  // while wanted: when the next sample is taken
  double easedAt_ = 0;
  EyeMatrices sampleEye_;
  // Brightness-weighted directions, in the room: the last sample's and as shown.
  std::array<Vec3, 2> sampledMoments_{}, shownMoments_{};
  PictureLights sampled_{}, shown_{};
};
