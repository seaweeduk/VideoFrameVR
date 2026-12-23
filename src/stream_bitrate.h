// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "stream_provider.h"

// One watch. A refused upgrade mustn't prevent a necessary drop.
class StreamBitrate {
 public:
  void interrupt();
  void refused(const StreamRequest& from, const StreamRequest& to);
  void unreachable(double now) { next_ = now + 5; }
  bool due(double now) const { return state_ != State::Refused && now >= next_; }
  std::optional<StreamQuality> sample(const PreparedStream& active, double now, double kbps,
                                      double buffered, bool waiting, bool idle);

 private:
  enum class State { Stable, Draining, Recovering, Refused };
  State state_ = State::Stable;
  double next_ = 0, since_ = 0, buffer_ = 0;
  double total_ = 0, firstWindow_ = 0;
  int samples_ = 0;
  uint64_t bytes_ = 0;
  double last_ = 0;
  double upgradeAfter_ = 0;
};
