// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "stream_provider.h"

// Registered before a server can start an encode. Even if a worker never
// hands its result to the player, dropping the lease queues the stop.
class StreamStops {
 public:
  StreamStops();
  ~StreamStops();
  StreamStops(const StreamStops&) = delete;
  StreamStops& operator=(const StreamStops&) = delete;
  StreamCleanup cleanup() const;
  // Only released leases, including the stop in progress. The playing
  // input must remain usable until its replacement is accepted.
  static bool retiring();
  void close();  // no more starts, finish outstanding stops

 private:
  struct Queue;
  std::shared_ptr<Queue> queue_;
};
