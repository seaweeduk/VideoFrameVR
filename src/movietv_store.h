// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

#include <future>

// The device belongs to the profile. A server id belongs to one user on
// one server; neither changes when the user signs in again.
struct MovieTvStore {
  std::string device;
  std::vector<MovieTvServer> servers;

  static std::string newId();
  static MovieTvStore load();  // once at startup
  std::future<bool> save() const;
};
