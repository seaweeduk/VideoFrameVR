// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "open_request.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

struct PlaybackStatus;
enum class StreamMode;

// Main thread. One watch per intentional open, however many times the
// player loads the video. All watches share one ordered delivery queue.
class PlaybackReporter {
 public:
  // A server that tracks each file separately needs the input that
  // reached its first picture, even if another has since replaced it. For
  // Plex it only names the conversion in use, if any.
  struct Input {
    std::string item, source, session;
    PlayerLoad::Part span{};
    StreamMode mode{};  // DirectPlay unless the server delivered a converted input
  };
  using Target = std::shared_ptr<const Input>;  // empty for whole-title reports

  struct Departure {
    Target target;
    std::optional<double> position;
    bool paused;
  };
  enum class Event { Start, Progress, Stop };
  struct Report {
    Event event;
    bool paused;
    std::optional<double> position, duration;  // title seconds, when known
    bool finished;  // Stop at end of file only
    Target target;
    std::optional<Departure> departing;  // only on the first report for a different file
  };
  // Capture the watch's identity by value. A request still running three
  // seconds into shutdown gets cancelled and may outlive the reporter.
  using Sink = std::function<void(const Report&, const std::atomic<bool>& cancel)>;
  using Checkpoint = std::function<void(const Report&)>;  // main thread, before queueing

  ~PlaybackReporter();
  void open(Sink sink, Checkpoint checkpoint = {});  // replaces even for an empty sink
  void shutdown();
  struct Frame {
    const PlaybackStatus& status;
    bool opened;         // VideoPlayer::takeOpened(), this load's first picture
    bool positionKnown;  // PlaybackStatus uses 0 for both unknown and the start
    Target presented;    // only on this input's first picture
    bool partEnded = false;
  };
  void update(const Frame& frame);
  void stop();  // close before EOF

 private:
  enum class Watch { Idle, WaitingForPicture, Watching, Seeking };
  Watch watch_ = Watch::Idle;
  std::shared_ptr<const Sink> sink_;
  Checkpoint checkpoint_;
  Report current_{};
  std::chrono::steady_clock::time_point nextProgress_;

  void send(Event event);
  struct Queue;
  std::shared_ptr<Queue> queue_;
  std::thread worker_;
};
