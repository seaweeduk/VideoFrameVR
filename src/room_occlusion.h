// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"
#include "room_asset.h"

#include <chrono>
#include <future>
#include <vector>

// One eye's list of the room triangles it can see: not facing away and not
// behind the room's own opaque surfaces. It holds for every eye position
// within kTravel of the one searched, in any view direction. A worker makes
// it once the head is still. The whole room is drawn until then. The last two
// are kept, as a viewer who looks away usually looks back.
class RoomOcclusion {
 public:
  static constexpr float kTravel = 0.035f;

  struct Visible {
    GpuBuffer indices;             // in the asset's order
    std::vector<uint32_t> before;  // how many indices are left before each triangle
  };

  ~RoomOcclusion();
  // Null while there is no list for this position. `time` in seconds.
  const Visible* visible(GpuContext& gpu, const RoomAsset& room, Vec3 eye, double time);

  // One flag per triangle.
  static std::vector<bool> hidden(const RoomAsset& room, Vec3 centre, float travel);

 private:
  struct Search {
    const RoomAsset* room = nullptr;
    Vec3 centre;
    Visible visible;
  };

  GpuContext* gpu_ = nullptr;
  Search found_[2];  // the one in use first
  Search next_;  // the worker's while job_ is valid
  std::future<void> job_;
  Vec3 still_;  // within a few millimetres of here since stillSince_
  double stillSince_ = 0;
  std::chrono::steady_clock::time_point retry_{};
  bool active_ = false;
  bool failed_ = false;
};
