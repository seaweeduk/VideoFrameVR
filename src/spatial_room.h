// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "spatial_scene.h"

#ifdef HAVE_STEAM_AUDIO
#include <phonon.h>
#include <memory>

class SpatialRoom {
 public:
  SpatialRoom();
  ~SpatialRoom();
  bool prepare(int sampleRate, int blockSize, IPLContext context, IPLHRTF hrtf);
  void reset();
  void process(const SpatialPose& pose, const float* const* inputs, const SpatialChannel* layout,
               int channels, float* left, float* right);

 private:
  struct State;
  std::unique_ptr<State> state_;
};
#endif
