#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

struct PlaybackStatus;

// Main thread. One watch per intentional open, however many times the
// player loads the video. All watches share one ordered delivery queue.
class PlaybackReporter {
 public:
  enum class Event { Start, Progress, Stop };
  struct Report {
    Event event;
    bool paused;
    std::optional<double> position, duration;  // file seconds, when known
    bool finished;  // Stop at end of file only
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
