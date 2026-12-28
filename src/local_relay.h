// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_install.h"
#include "relay_sources.h"

#include <sys/types.h>

namespace relay {

// Owned and driven by the link worker, including while it talks to a PC.
// Only a launch can supply the loopback address and its short-lived key.
class LocalRelay {
 public:
  using Clock = std::chrono::steady_clock;
  using State = RelayStatus::Local;
  struct Launch {
    std::string id, token;
    int port = 0;
  };

  LocalRelay();
  ~LocalRelay();
  LocalRelay(const LocalRelay&) = delete;
  LocalRelay& operator=(const LocalRelay&) = delete;
  void start();  // waits a moment for a new version that is being fetched
  RelayInstall& install() { return install_; }
  bool installed() const { return install_.status().active(); }
  bool remove();
  void retryTools();
  SourcesView sources(const RelaySources::Visit& visit, bool locked,
                      std::optional<SourcesVisit::Submission> submission);
  void update(Clock::time_point now, bool inUse);
  void fail();
  State state() const { return state_; }
  const Launch& launch() const { return launch_; }
  void fill(RelayStatus& status) const;
  bool changed(const RelayStatus& status) const;
  int fd() const { return output_; }
  Clock::time_point nextWake() const;

 private:
  void launchChild();
  bool spawn();
  bool drain();
  bool event(const std::string& line);
  bool reaped();
  void stop(State result);

  RelayInstall install_;
  State state_ = State::Hidden, result_ = State::Stopped;
  Clock::time_point deadline_{};
  Launch launch_;
  RelaySources sources_;
  RelayStatus::Tools tools_ = RelayStatus::Tools::Checking;
  std::string progress_, line_, version_;
  int input_ = -1, output_ = -1;
  pid_t pid_ = -1;
};

}  // namespace relay
