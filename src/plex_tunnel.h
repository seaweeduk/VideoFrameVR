// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <memory>
#include <thread>

struct MovieTvOrigin;

namespace plex {

// Native HLS opens its own sockets. Bridge only the verified DNS override
// for this input, leaving TLS (including hostname verification) end to end.
class Tunnel {
 public:
  static std::shared_ptr<Tunnel> open(const MovieTvOrigin& origin);
  ~Tunnel();
  uint16_t port() const { return port_; }
  void cancel();  // last input release, never waits
  void finish();  // stop worker only

 private:
  Tunnel() = default;
  uint16_t port_ = 0;
  int wake_ = -1;
  std::thread worker_;
};

}  // namespace plex
