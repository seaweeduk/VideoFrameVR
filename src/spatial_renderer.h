// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <memory>

enum class SpatialChannel;
class SpatialScene;

// One audio stream. Prepare off the audio thread, then process consecutive
// 256-sample planar blocks at 48 kHz. Reset on seeks and layout changes.
class SpatialRenderer {
 public:
  explicit SpatialRenderer(SpatialScene& scene);
  ~SpatialRenderer();

  bool prepare(int sampleRate, int blockSize);
  void reset();
  void process(const float* const* inputs, const SpatialChannel* layout, int channels, float* left,
               float* right);

 private:
  struct State;
  SpatialScene& scene_;
  std::unique_ptr<State> state_;
};
