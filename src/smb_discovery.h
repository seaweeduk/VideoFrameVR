// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "async.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

// A two-second IPv4 mDNS/WS-Discovery look on a worker thread. No daemon needed.
// Replacement and destruction never wait for the network.
class SmbDiscovery {
 public:
  struct Server {
    std::string name;
    std::string address;
  };
  SmbDiscovery() = default;
  ~SmbDiscovery();
  SmbDiscovery(const SmbDiscovery&) = delete;
  SmbDiscovery& operator=(const SmbDiscovery&) = delete;
  // A new scan replaces an unfinished one; existing results stay until poll().
  void scan();
  // Takes a finished scan; true only if servers() changed.
  bool poll();
  const std::vector<Server>& servers() const { return servers_; }
  // True until poll() takes the finished result.
  bool scanning() const { return scan_.running(); }

 private:
  Async<std::vector<Server>> scan_;
  std::shared_ptr<std::atomic<bool>> cancelled_;  // the last scan's
  std::vector<Server> servers_;
};
