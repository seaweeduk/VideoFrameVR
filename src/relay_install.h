// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_release.h"

#include <future>

namespace relay {

// Driven by the link worker. Manual requests take precedence over discovery.
// A pending version is tried on the next start, never swapped under playback.
class RelayInstall {
 public:
  enum class Request { Check, Install, Cancel };
  enum class Policy { Wait, Offer, Automatic };
  static Policy policy(const RelayLink::Frame& frame, Policy previous);
  RelayInstall();
  ~RelayInstall();
  void request(Request request);
  void update(Policy policy);
  const RelayInstallStatus& status() const { return status_; }
  bool busy() const;
  bool fetching() const { return status_.phase == Phase::Downloading || status_.phase == Phase::Verifying; }
  bool beginRemoval();
  void finishRemoval();
  bool activate();
  std::filesystem::path prepare();
  void connected();
  bool rollback();

 private:
  using Phase = RelayInstallStatus::Phase;
  void initialize();
  bool openDirectory();
  void load();
  bool select(const std::string& current, const std::string& next);
  void discard(const std::string& version);
  void begin(Request request);
  void poll();
  void finish(Phase result);

  RelayInstallStatus status_;
  std::filesystem::path directory_;
  int lock_ = -1;
  std::string current_, next_;
  std::string failed_;  // didn't start; only the viewer can ask for it again
  enum class Launch { Normal, Trial } launch_ = Launch::Normal;
  enum class Discovery { Pending, Active, Done } discovery_ = Discovery::Pending;
  RelayRelease offer_;
  RelayRelease::Transfer transfer_;
  std::future<Phase> job_;
};

}  // namespace relay
