// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "spatial_scene.h"

#include <atomic>
#include <memory>
#include <thread>

struct mpv_handle;
class SpatialRenderer;

// One per player. The playback core owns the renderer after preparation.
// VideoPlayer stops that core before destroying this object.
class SpatialOutput {
 public:
  SpatialOutput();
  ~SpatialOutput();
  void attach(mpv_handle* mpv);  // before mpv_initialize
  bool available() const { return state_.load() != State::Unavailable; }
  bool unsupportedTrack() const { return enabled_ && state_ == State::UnsupportedTrack; }
  bool active() const { return enabled_ && state_ == State::Active; }
  void setEnabled(bool enabled);
  SpatialScene& scene() { return scene_; }

 private:
  void prepare();
  static int accept(void* ctx, const unsigned char* speakers, int channels);
  static int render(void* ctx, const float* const* planes, const unsigned char* speakers,
                    int channels, float* left, float* right, int reset);

  enum class State { Unavailable, Idle, Preparing, Ready, Active, UnsupportedTrack };
  std::atomic<State> state_{State::Unavailable};
  std::atomic<bool> enabled_{false};  // requested, including while preparing
  SpatialScene scene_;
  std::unique_ptr<SpatialRenderer> renderer_;
  std::thread worker_;
};
