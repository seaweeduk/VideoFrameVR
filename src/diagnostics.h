// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

struct MenuCommand;
struct Settings;

// Check once when opening Share logs, before offering either action.
bool hasRelayLogs();
// Writes the zip; returns its path, or "" with `error` set.
std::string saveDiagnostics(std::string& error, bool includeRelay);

// Only the explicit send action contacts the diagnostics service.
class DiagnosticsExport {
 public:
  enum class State { Idle, Saving, Saved, Failed, Sending, Sent, SendFailed, TooLarge, Limited };

  ~DiagnosticsExport();
  bool handle(const MenuCommand& command, const Settings& settings);
  void poll();
  State state() const { return state_; }
  const std::string& result() const { return result_; }  // file name or report code

 private:
  std::thread worker_;
  std::mutex lock_;
  std::atomic<bool> stopping_{false};
  struct Finished {
    State state;
    std::string result;
  };
  Finished save(bool includeRelay);
  Finished send(const Settings& settings, bool includeRelay);
  Finished upload(const std::string& zip, const std::string& withRelay);
  Finished post(const std::string& body);
  std::optional<Finished> finished_;
  State state_ = State::Idle;
  std::string result_;
};
