// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_link.h"

#include <nlohmann/json_fwd.hpp>

namespace relay {

// One authenticated link. Only Relay merges entries. The worker carries
// the last committed record between links, never the visible video rows.
class SubscriptionSync {
 public:
  static constexpr int kVersion = 1;
  static constexpr size_t kLimit = 2 << 20;
  using State = RelayStatus::Sync;

  State state() const { return state_; }
  static bool currentProtocol(const nlohmann::json& message);
  void hint(const nlohmann::json& message, bool sharing);
  void permission(bool sharing);
  // Pending -> Sending. The chosen group must be on disk before the POST.
  std::optional<std::string> request();
  void answer(long status, const std::string& body);

 private:
  struct Snapshot {
    std::string group, revision, collection, record = "null";
  };
  static std::optional<Snapshot> decode(const std::string& body, bool stored);
  static bool save(const Snapshot& copy);
  bool load();
  void reconcile(bool sharing);

  State state_ = State::Waiting;
  Snapshot copy_;
  std::string group_, revision_;  // latest approved hint
  std::string requested_;         // revision at the start of this POST
};

}  // namespace relay
