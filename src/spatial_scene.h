// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <array>
#include <atomic>

// In the same order as the per-seat speaker bake. A track uses a subset.
enum class SpatialChannel {
  Left, Right, Center, Lfe, SideLeft, SideRight, BackLeft, BackRight, BackCenter,
  InnerLeft, InnerRight, WideLeft, WideRight,
  Top, TopFrontLeft, TopFrontCenter, TopFrontRight, TopBackLeft, TopBackCenter, TopBackRight,
  TopSideLeft, TopSideRight, SurroundLeft, SurroundRight, Count
};
constexpr int kSpatialSpeakers = static_cast<int>(SpatialChannel::Count);
constexpr int kSpatialPlanes = 16;  // up to a discrete 9.1.6 mix

struct AcousticSeat;

struct SpatialPose {
  // Listener coordinates: forward is -Z. The centre is also used for mono.
  std::array<Vec3, kSpatialSpeakers> speakers{};
  Mat4 roomToHead;
  const AcousticSeat* seat = nullptr;  // immutable, built into the executable
  float roomEffect = 0;
  // Movable screens only. The floor stays horizontal as the screen tilts.
  Vec3 up;
  float height = 0, groundLow = 0, groundHigh = 0;
  std::array<float, kSpatialSpeakers> distances{};
  int dialogueDb = 0, surroundDb = 0, lfeDb = 0;
  bool reduceLoud = false;
};

// A missed update costs one pose, never an audio underrun or a blocked XR frame.
class SpatialScene {
 public:
  void publish(const SpatialPose& pose) {
    if (busy_.test_and_set(std::memory_order_acquire)) return;
    pose_ = pose;
    busy_.clear(std::memory_order_release);
  }

  void read(SpatialPose& pose) const {
    if (busy_.test_and_set(std::memory_order_acquire)) return;
    pose = pose_;
    busy_.clear(std::memory_order_release);
  }

 private:
  mutable std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
  SpatialPose pose_;
};
