// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "bars_follow.h"
#include "direct_pipelines.h"
#include "gl_util.h"
#include "gpu_context.h"

#include <cstdint>

class DirectFrame;
class DirectVideo;

// Looks at a video's new frames while its bars are hidden or it is shown
// whole (picture_bars.h): BarsStrips' single taps, read on the GPU and
// read back once done, never waited for. A frame mpv handed out is read as
// decoded, in a one-shot Vulkan submission once its conversion is done
// (DirectVideo::conversionDone); the image mpv drew, by GL, with a fence. Its pipelines, images and buffers are made at its first look.
// Main thread, with the GL context current.
class BarsProbe {
 public:
  static constexpr int kSlots = 3;  // looks on their way

  BarsProbe(GpuContext& gpu, DirectVideo* direct) : gpu_(gpu), direct_(direct) {}
  BarsProbe(const BarsProbe&) = delete;
  BarsProbe& operator=(const BarsProbe&) = delete;
  ~BarsProbe();

  // A look at one frame, and what the caller wants back with its answer.
  struct Look {
    uint64_t generation = 0;  // the caller's: answers of another are stale
    uint64_t frame = 0;       // VideoPlayer::NewestPicture::frame
    uint64_t iteration = 0;   // the caller's loop iteration
    bool shown = false;       // the frame was shown already
    BarsStrips strips;
    BarsLevels levels;  // the GL image's (drawnLevels); a frame handed out reads decodedLevels()
  };
  // Submits a look at `direct`, else at the GL `texture`: submitted; not
  // yet (the frame's conversion is still running: the same frame later);
  // no slot free (looks on their way); or failed (the probe can't read
  // this frame: no pipeline for its kind, its resources, a submission).
  enum class Looked { Submitted, NotYet, NoSlot, Failed };
  Looked look(const Look& look, DirectFrame* direct, GLuint texture);
  // A finished look's answer, oldest first, never waiting. `failed`: its
  // readback failed (look is Other).
  struct Answer {
    Look asked;
    BarsLook look = BarsLook::Faint;
    bool failed = false;
  };
  bool take(Answer& answer);
  // Looks on their way, whose answers take() will give.
  bool busy() const { return inFlight_ > 0; }

 private:
  enum class Route { Vulkan, Gl };
  // A slot: free, or a look on its way (by Vulkan to its timeline value, or
  // by GL to its fence).
  enum class SlotStage { Free, InFlight };
  struct Slot {
    SlotStage stage = SlotStage::Free;
    Route route = Route::Vulkan;
    uint64_t value = 0;     // Vulkan's
    GLsync fence = nullptr;  // GL's
    uint64_t order = 0;     // submission order
    Look asked;
  };
  // What each route's resources are: not made yet, made, or failed to be made.
  enum class Made { Not, Ready, Failed };

  bool makeVulkan();
  bool makeGl();
  Looked lookVulkan(Slot& slot, DirectFrame& frame, int index);
  bool lookGl(Slot& slot, GLuint texture, int index);
  // The slot's taps once done; nullptr while on its way.
  const uint8_t* taps(Slot& slot, int index, bool& failed);
  void destroyGl();

  GpuContext& gpu_;
  DirectVideo* direct_;
  Slot slots_[kSlots];
  uint64_t looks_ = 0;  // submitted
  int inFlight_ = 0;    // slots InFlight

  Made vulkan_ = Made::Not;
  GpuImage image_;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  DirectPipelines pipelines_;
  GpuBuffer buffer_;  // kSlots images' worth, read by the CPU

  Made gl_ = Made::Not;
  GLuint program_ = 0, vao_ = 0, sampler_ = 0, target_ = 0, fbo_ = 0;
  GLuint pbo_[kSlots] = {};
  GLint uTex_ = -1, uArea_ = -1, uSeed_ = -1;
  uint8_t glTaps_[BarsStrips::kMost * BarsStrips::kTaps] = {};
};
