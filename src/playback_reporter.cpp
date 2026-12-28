// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "playback_reporter.h"

#include "playback_session.h"

#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <utility>

struct PlaybackReporter::Queue {
  struct Job {
    std::shared_ptr<const Sink> sink;
    Report report;
  };
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> jobs;
  enum class State { Running, Draining, Done };
  State state = State::Running;
  std::atomic<bool> cancel{false};

  void run() {
    for (;;) {
      Job job;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return !jobs.empty() || state == State::Draining; });
        if (jobs.empty() || cancel) {
          state = State::Done;
          wake.notify_one();
          return;
        }
        job = std::move(jobs.front());
        jobs.pop_front();
      }
      try {
        (*job.sink)(job.report, cancel);
      } catch (...) {
        std::fprintf(stderr, "Playback report failed\n");
      }
    }
  }
};

PlaybackReporter::~PlaybackReporter() { shutdown(); }

void PlaybackReporter::shutdown() {
  stop();
  if (!worker_.joinable()) return;
  std::unique_lock lock(queue_->mutex);
  queue_->state = Queue::State::Draining;
  queue_->wake.notify_one();
  if (queue_->wake.wait_for(lock, std::chrono::seconds(3),
                            [&] { return queue_->state == Queue::State::Done; })) {
    lock.unlock();
    worker_.join();
  } else {
    queue_->cancel = true;
    worker_.detach();  // the worker owns its queue and the outstanding request
  }
}

void PlaybackReporter::send(Event event) {
  current_.event = event;
  if (checkpoint_) checkpoint_(current_);
  if (!queue_) {
    queue_ = std::make_shared<Queue>();
    worker_ = std::thread(&Queue::run, queue_);
  }
  {
    std::lock_guard lock(queue_->mutex);
    queue_->jobs.push_back({sink_, current_});
  }
  current_.departing.reset();
  queue_->wake.notify_one();
}

void PlaybackReporter::open(Sink sink, Checkpoint checkpoint) {
  stop();
  if (!sink) return;
  sink_ = std::make_shared<const Sink>(std::move(sink));
  checkpoint_ = std::move(checkpoint);
  current_ = {};
  watch_ = Watch::WaitingForPicture;
}

void PlaybackReporter::stop() {
  if (watch_ == Watch::Watching || watch_ == Watch::Seeking) send(Event::Stop);
  watch_ = Watch::Idle;
  sink_.reset();
  checkpoint_ = {};
}

void PlaybackReporter::update(const Frame& frame) {
  const PlaybackStatus& s = frame.status;
  if (watch_ == Watch::Idle || !s.video || s.failure != PlaybackFailure::None) return;
  // During a crossing the player already wants the next file. Keep the
  // outgoing position until a picture actually arrives, even on Quit.
  if (frame.partEnded && current_.target) {
    current_.position = current_.target->span.end;
    return;
  }
  if (s.loading) return;
  const bool start = watch_ == Watch::WaitingForPicture;
  if (start && !frame.opened) return;
  if (start) watch_ = Watch::Watching;

  const bool paused = !s.playing;
  bool changed = current_.paused != paused;
  if (frame.opened && frame.presented) {
    const auto& old = current_.target;
    const auto& next = frame.presented;
    if (old && (old->item != next->item || old->source != next->source)) {
      current_.departing = Departure{old, current_.position, current_.paused};
      current_.position.reset();
    }
    changed |= current_.departing.has_value() || (old && old->session != next->session);
    current_.target = next;
  }
  current_.paused = paused;
  if (s.duration > 0 && std::isfinite(s.duration)) current_.duration = s.duration;
  if (s.seeking) {
    watch_ = Watch::Seeking;
  } else if (!s.buffering && frame.positionKnown && s.position >= 0 && std::isfinite(s.position)) {
    // A quick seek can start and land between two polls.
    changed |= watch_ == Watch::Seeking || !current_.position ||
               std::abs(s.position - *current_.position) > 1;
    current_.position = s.position;
    watch_ = Watch::Watching;
  }

  const auto now = std::chrono::steady_clock::now();
  if (start) send(Event::Start);
  if (s.ended && !s.seeking && !s.buffering) {
    if (current_.departing) send(Event::Progress);
    current_.finished = true;
    stop();
    return;
  }
  if (!start) {
    if (!changed && now < nextProgress_) return;
    send(Event::Progress);
  }
  nextProgress_ = now + std::chrono::seconds(10);
}
