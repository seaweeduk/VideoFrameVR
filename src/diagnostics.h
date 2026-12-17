#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

struct MenuCommand;
struct Settings;

// Writes the zip; returns its path, or "" with `error` set.
std::string saveDiagnostics(std::string& error);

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
  Finished save();
  Finished send(const Settings& settings);
  Finished upload(const std::string& zip);
  std::optional<Finished> finished_;
  State state_ = State::Idle;
  std::string result_;
};
