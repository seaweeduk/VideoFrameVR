// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "environment.h"
#include "gpu_context.h"
#include "texture.h"

#include <future>
#include <variant>

struct RoomAsset;

// Only the rooms selected for browsing and flat playback stay on the GPU.
// Prepare one replacement at a time, including when the user clicks ahead.
class RoomCache {
 public:
  struct Room {
    GpuBuffer mesh;
    VkDeviceSize indexOffset = 0;
    uint32_t indexCount = 0;
    GpuImage image;
    Texture atlas;
  };

  ~RoomCache();
  bool init(GpuContext& gpu, Environments initial);
  Environments update(Environments wanted);
  const Room& operator[](int index) const { return rooms_[index]; }

 private:
  struct Reading {
    Environment id;
    std::future<const RoomAsset*> asset;
  };
  struct Copying {
    Environment id;
    const RoomAsset* asset;
    std::future<void> done;
  };
  struct Failed {
    Environments selection;  // retry only on another selection
  };
  bool advance(Environments wanted);
  void useReady(Environments wanted);
  bool allocateStaging(const RoomAsset& asset);
  bool upload(Room& room, const RoomAsset& asset);
  void release(Room& room);

  GpuContext* gpu_ = nullptr;
  Room rooms_[kEnvironmentCount];
  Environments active_;
  GpuBuffer staging_;
  std::variant<std::monostate, Reading, Copying, Failed> job_;
};
