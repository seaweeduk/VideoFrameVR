// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_release.h"

#include <future>

namespace relay {

// Driven by the link worker. Only an explicit request starts a transfer.
// A pending version is tried on the next start, never swapped under playback.
class RelayInstall {
 public:
  enum class Request { Check, Install, Cancel };
  RelayInstall();
  ~RelayInstall();
  void request(Request request);
  void update();
  const RelayInstallStatus& status() const { return status_; }
  bool busy() const;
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
  void finish(Phase result);

  RelayInstallStatus status_;
  std::filesystem::path directory_;
  int lock_ = -1;
  std::string current_, next_;
  enum class Launch { Normal, Trial } launch_ = Launch::Normal;
  RelayRelease offer_;
  RelayRelease::Transfer transfer_;
  std::future<Phase> job_;
};

}  // namespace relay
