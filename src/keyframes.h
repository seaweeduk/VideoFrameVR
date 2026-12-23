// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "media_decode.h"

#include <cstdint>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVFrame;
struct SwsContext;

// One sample, 8 bits: YUV 4:4:4 planes (the decoder's range), or luma alone
// (full range) in plane 0.
struct Sample {
  int width = 0, height = 0;
  std::vector<uint8_t> plane[3];
};

// A video opened for its keyframes alone, decoded quickly and roughly on two
// threads beside playback.
class Keyframes {
 public:
  Keyframes(const std::string& path, Interrupt& interrupt, int requestBytes);
  ~Keyframes();
  Keyframes(const Keyframes&) = delete;
  Keyframes& operator=(const Keyframes&) = delete;

  bool open() const { return codec_ != nullptr; }
  // The keyframe at or before this part of the video (or at or after it),
  // as decoded, until the next one; nullptr if there is none.
  const AVFrame* at(double fraction, bool after = false);
  // The last keyframe at() gave: its timestamp, else its packet's dts (an
  // AVI's packed B-frames leave the frame none); AV_NOPTS_VALUE if neither.
  int64_t keyTime() const;
  // A frame shrunk to `width` pixels across (and `height` down, else as
  // the frame's shape) into `out`, as YUV 4:4:4 planes or its full range
  // luma alone.
  bool shrink(const AVFrame* frame, int width, bool luma, Sample& out, int height = 0);

 private:
  Interrupt& interrupt_;
  MediaInput input_;
  bool preview_;
  AVCodecContext* codec_ = nullptr;
  SwsContext* sws_ = nullptr;
  AVFrame* frame_ = nullptr;  // the last keyframe decoded
  int stream_ = -1;
  double duration_ = 0;
  int64_t keyDts_ = INT64_MIN;  // the last key packet's dts (AV_NOPTS_VALUE: none)
};
