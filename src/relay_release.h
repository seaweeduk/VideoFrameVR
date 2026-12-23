// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_link.h"

#include <atomic>
#include <filesystem>

namespace relay {

// The verified offer binds a later Install press to the exact release shown.
struct RelayRelease {
  using Phase = RelayInstallStatus::Phase;
  std::string version, manifest, signature;
  size_t bytes = 0;

  struct Transfer {
    std::atomic<bool> cancel{false};
    std::atomic<unsigned> percent{0};
  };
  static bool pinned();
  static bool validVersion(const std::string& version, const std::string& after = {});
  Phase check(const std::string& current, Transfer& transfer);
  Phase stage(const std::filesystem::path& slot, Transfer& transfer) const;
  static bool verified(const std::filesystem::path& slot);
};

// Run the profile-free identity query with the same environment as a child.
std::string relayIdentity(const std::filesystem::path& binary, const std::atomic<bool>& cancel);

}  // namespace relay
