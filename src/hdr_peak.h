// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <vector>

class DirectFrame;
class DirectVideo;

// The tone curve's values for an HDR frame, which the HDR builds of the video
// shaders read in place of Kr, Kb (YuvColor::matrix, hdr.glsl's hdrToSdr):
// the light (reference whites, after the slope) where the curve's knee
// starts, below which it leaves light as it is, and the scene's slope. A
// negative knee: the curve has none (the peak after the slope is at most
// reference white), and is the peak's light, where light clips. The default
// clips at reference white.
struct HdrTone {
  float knee = -1.0f;
  float slope = 1.0f;
  bool operator==(const HdrTone& o) const { return knee == o.knee && slope == o.slope; }
};

// SMPTE ST 2084's signal for light in reference whites (203 cd/m²), and the
// light of a signal.
double pqSignal(double referenceWhites);
double pqLight(double signal);

// A scene's brightness as mpv's vo_gpu filters it (hdr-compute-peak,
// hdr_update_peak in video_shaders.c), apart from how it is measured: pure
// maths, which scratch probes drive with recorded measurements. Before any
// measurement it is a typical HDR10 scene (mastered to 1,000 cd/m², not
// scaled down).
class HdrScene {
 public:
  struct Measured {
    double average = 0.0;  // the exponent of the mean log of each sample's light
    double peak = 0.0;     // the brightest sample's light
  };
  // The first measurement after a restart, as it is.
  void start(const Measured& measured);
  // Each later one, `frames` frames after the last: mpv's low-pass filter (a
  // time constant of kDecay frames), pulled towards the new scene from
  // kCutLow dB of change in its average and fully from kCutHigh.
  void take(const Measured& measured, int frames = 1);
  // mpv's curve for it: the peak (at least reference white) scaled down with
  // the average where that is above SDR's.
  HdrTone tone() const;
  double average() const { return average_; }
  double peak() const { return peak_; }

 private:
  static constexpr int kWindow = 8;
  // A grid of samples misses small highlights and would read a dim peak:
  // what goes into the filter is the brightest of the last kWindow
  // measurements since a cut (each on a grid moved within its cells), which
  // brings it close to every pixel's.
  double windowPeak(const Measured& measured, bool cut);

  double average_ = 0.25;
  double peak_ = 1000.0 / 203.0;
  std::array<double, kWindow> recent_{};  // a ring
  int recentCount_ = 0, recentNext_ = 0;
};

// How bright the scene of HDR video (PQ or HLG) is, for its tone curve, as
// mpv's vo_gpu measures it, through HdrScene. mpv takes every pixel, which
// costs the Frame 15 to 25 times what it can spare (texture reads alone);
// this takes a grid of samples (hdr_peak.frag), moved within its cells each
// time, at most about 30 times a second; the filter steps by the frames since
// the last one, so its time constant stays mpv's 20 frames at 60 fps. A
// second pass (hdr_peak_reduce.frag) sums the grid's pixels into a few, so
// the CPU reads 4.5 kilobytes. Both are submitted after the frame that
// first drew the measured frame has gone to the compositor
// (submitMeasurement(), after xrEndFrame, as DirectDepth's reads), so they
// queue behind that frame's work and the runtime's, and ahead of the next
// frame's. A frame takes tone() when it is accepted and keeps it, as mpv's
// frame takes the state its predecessors left. Owned by DirectVideo. Main
// thread.
class HdrPeak {
 public:
  // Off: no HDR video. Waiting: a new video or a seek: scene_ stands in (the
  // scene before a seek, a typical one for a new video), and the next
  // measurement replaces it. Tracking: each measurement goes through the
  // filter.
  enum class State { Off, Waiting, Tracking };

  HdrPeak() = default;
  HdrPeak(const HdrPeak&) = delete;
  HdrPeak& operator=(const HdrPeak&) = delete;
  ~HdrPeak();

  // At startup, once direct knows whether it takes Q10C frames: the passes'
  // resources. False if any could not be made (no HDR video is measured).
  bool init(GpuContext& gpu, DirectVideo& direct);
  // HDR video or not. Off without init()'s resources.
  void setActive(bool active);
  void reset(bool newVideo);
  HdrTone tone() const { return scene_.tone(); }
  // A frame drawn for the first time in the submission just made: measured
  // by the next submitMeasurement(), unless that would take more than about
  // 30 a second (while Tracking and playing: at 60 fps every other frame).
  void measure(DirectFrame& frame);
  // After the frame's xrEndFrame: the queued measurement's passes.
  void submitMeasurement();

  struct Input {
    bool paused = false;  // the player's: no next frame comes to correct the shown one
  };
  // Takes in the measurements the GPU has finished. Returns the serial of a
  // frame that is to take tone() again: the first measured after reset(), or
  // one measured while paused; else 0.
  uint64_t update(const Input& input);

 private:
  struct InFlight {
    uint64_t value = 0;       // frame timeline
    uint64_t serial = 0;      // the frame's
    uint64_t generation = 0;  // reset()s so far when submitted
    int slot = 0;
    int frames = 1;  // since the last measured
  };
  bool initReduce();
  HdrScene::Measured read(int slot) const;
  void submit(DirectFrame& frame);
  void recordReduce(VkCommandBuffer cmd, int slot);
  void dropQueued();

  GpuContext* gpu_ = nullptr;
  DirectVideo* direct_ = nullptr;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;  // the planes'
  VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE, tp10Layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE, tp10Pipeline_ = VK_NULL_HANDLE;
  GpuImage image_;  // the grid's pixels
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  VkRenderPass reducePass_ = VK_NULL_HANDLE;
  VkPipelineLayout reduceLayout_ = VK_NULL_HANDLE;
  VkPipeline reducePipeline_ = VK_NULL_HANDLE;
  VkSampler gridSampler_ = VK_NULL_HANDLE;  // nearest: the grid's format need not filter
  GpuImage reduced_;
  VkFramebuffer reduceFramebuffer_ = VK_NULL_HANDLE;
  GpuBuffer results_;  // a slot's worth for each measurement in flight

  State state_ = State::Off;
  HdrScene scene_;
  uint64_t generation_ = 0;
  uint64_t lastSerial_ = 0;          // the last frame measure() took
  uint64_t lastMeasured_ = 0;        // the last measured frame's serial; 0 none since reset()
  int queuedFrames_ = 1;             // queued_'s frames since the last measured
  double lastSeen_ = -1.0;           // when the last new frame was drawn (seconds, steady clock)
  double frameInterval_ = 1.0 / 24;  // between new frames, averaged
  bool paused_ = false;              // the last update()'s
  DirectFrame* queued_ = nullptr;    // pinned until submitted
  std::vector<InFlight> inFlight_;
  uint32_t grids_ = 0;  // measured: the grid's offset moves with each
};
