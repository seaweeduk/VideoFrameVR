// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_stops.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace {
// The player has one stop queue. Don't take its lock on every frame.
std::atomic<unsigned> retiringCount{0};
}

bool StreamStops::retiring() {
  return retiringCount != 0;
}

struct StreamStops::Queue {
  enum class State { Idle, Running, Draining, Done };
  State state = State::Idle;
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<StreamStop> stops;
  size_t outstanding = 0;  // includes starts which haven't answered yet
  std::atomic<bool> cancel{false};

  struct Lease {
    std::shared_ptr<Queue> queue;
    StreamStop stop;
    ~Lease() {
      std::lock_guard lock(queue->mutex);
      queue->stops.push_back(std::move(stop));
      ++retiringCount;
      queue->changed.notify_all();
    }
  };

  void run() {
    std::unique_lock lock(mutex);
    for (;;) {
      changed.wait(lock, [&] { return !stops.empty() || (state == State::Draining && !outstanding); });
      if (stops.empty()) {
        state = State::Done;
        changed.notify_all();
        return;
      }
      auto stop = std::move(stops.front());
      stops.pop_front();
      lock.unlock();
      try {
        stop(cancel);
      } catch (...) {
        std::fprintf(stderr, "Stopping the stream failed\n");
      }
      --retiringCount;
      lock.lock();
      --outstanding;
    }
  }
};

StreamStops::StreamStops() : queue_(std::make_shared<Queue>()) {}

StreamCleanup StreamStops::cleanup() const {
  return [q = queue_](StreamStop stop) -> StreamLease {
    std::lock_guard lock(q->mutex);
    if (q->state == Queue::State::Idle) {
      std::thread(&Queue::run, q).detach();
      q->state = Queue::State::Running;
    }
    if (q->state != Queue::State::Running) return {};
    ++q->outstanding;
    return StreamLease(new Queue::Lease{q, std::move(stop)});
  };
}

void StreamStops::close() {
  std::lock_guard lock(queue_->mutex);
  if (queue_->state == Queue::State::Idle) queue_->state = Queue::State::Done;
  if (queue_->state == Queue::State::Running) queue_->state = Queue::State::Draining;
  queue_->changed.notify_all();
}

StreamStops::~StreamStops() {
  close();
  std::unique_lock lock(queue_->mutex);
  if (!queue_->changed.wait_for(lock, std::chrono::seconds(3),
                                [&] { return queue_->state == Queue::State::Done; }))
    queue_->cancel = true;
}
