// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "remote_connection.h"

#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace remote {

Connection::Connection(std::string name, const MakeBackend& make)
    : root(std::move(name)), wake_(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)), backend_(make(*this)),
      worker_([this] { run(); }) {}

Connection::~Connection() {
  { std::lock_guard lock(mutex_); stop_ = true; }
  notify();
  worker_.join();
  ::close(wake_);
}

void Connection::notify() { uint64_t n = 1; (void)::write(wake_, &n, sizeof(n)); }

void Connection::post(std::function<void()> job, bool priority) {
  { std::lock_guard lock(mutex_); (priority ? urgent_ : background_).push_back(std::move(job)); }
  notify();
}

void Connection::destroy(bool retry) {
  using Link = Stream::Link;
  for (auto& s : streams) {
    std::lock_guard lock(s->mutex);
    const Link link = s->link;
    const bool reconnects = retry && !s->cancelled && !s->growing &&
                            (link == Link::Open || link == Link::Lost || link == Link::Reconnecting);
    s->link = reconnects ? Link::Reconnecting : Link::Closed;
    if (reconnects && !s->lostSince) s->lostSince = Clock::now();
  }
  backend_->disconnect();
  ++epoch;
  for (auto& s : streams) {
    std::lock_guard lock(s->mutex);
    s->blocks.clear();
    s->cv.notify_all();
  }
  if (!retry) streams.clear();
}

bool Connection::reconnect() {
  using Link = Stream::Link;
  const auto it = std::find_if(streams.begin(), streams.end(),
                               [](auto& s) { return s->link == Link::Reconnecting; });
  if (it == streams.end()) return false;
  const auto s = *it;
  if (Clock::now() < retryAt_) return false;
  Status status = Status::Offline;
  Handle handle;
  if (!s->cancelled && !s->givesUp()) {
    if (!s->playback) deadline = *s->lostSince + ReadAhead::kRetryFor;
    status = backend_->open(s->locator, handle);
    deadline.reset();
  }
  std::lock_guard lock(s->mutex);
  if (status == Status::Ok) {
    s->handle = handle;
    ++s->generation;
    s->windows.clear();
    if (s->link == Link::Reconnecting) s->link = Link::Open;  // else ended while it opened
  } else if (s->cancelled || status != Status::Offline || s->givesUp()) {
    s->link = Link::Closed;
    s->cv.notify_all();
  } else {
    retryAt_ = Clock::now() + s->retryPause();
  }
  return true;
}

void Connection::fill() {
  using Link = Stream::Link;
  streams.erase(std::remove_if(streams.begin(), streams.end(),
                               [](auto& s) { return s->link == Link::Closed; }), streams.end());
  if (!backend_->connected()) return;
  const bool playing = std::any_of(streams.begin(), streams.end(),
                                   [](auto& s) { return s->playback && s->link != Link::Closed; });
  for (auto& s : streams) {
    std::lock_guard lock(s->mutex);
    const Link link = s->link;
    if (link != Link::Open && link != Link::Failed) continue;  // closing, or the connection is ending
    if (s->cancelled || link == Link::Failed) {
      if (s->lengthQuery == Stream::LengthQuery::Asking ||
          std::any_of(s->blocks.begin(), s->blocks.end(), [](auto& b) { return b.pending; }))
        continue;
      s->link = Link::Closing;
      backend_->closeStream(*s);
      continue;
    }
    if (s->lengthQuery == Stream::LengthQuery::Asked) {
      s->lengthQuery = Stream::LengthQuery::Idle;
      backend_->refresh(s);
    }
    if (s->windows.empty()) s->seek(s->position);
    s->retire();
    if (!s->playback && playing) continue;  // a download's reads wait
    s->queue(backend_->blockSize(), s->handle.length);
    for (auto& b : s->blocks)
      if (!b.pending && !b.done && b.generation == s->generation) backend_->read(*s, b);
  }
}

bool Connection::pump(int timeout) {
  fill();
  // Awaiting replies, closing or reconnecting have deadlines to look at.
  if (timeout < 0 && (backend_->busy() || std::any_of(streams.begin(), streams.end(), [](auto& s) {
                        return s->link != Stream::Link::Open;
                      })))
    timeout = 20;
  pollfd fds[2] = {{backend_->fd(), backend_->events(), 0}, {wake_, POLLIN, 0}};
  const int rc = poll(fds, 2, timeout);
  if (fds[1].revents) { uint64_t n; (void)::read(wake_, &n, sizeof(n)); }
  if ((rc < 0 && errno != EINTR) || !backend_->service(fds[0].revents)) return false;
  return std::none_of(streams.begin(), streams.end(),
                      [](auto& s) { return s->link == Stream::Link::Lost; });
}

void Connection::run() {
  for (;;) {
    std::function<void()> job;
    {
      std::lock_guard lock(mutex_);
      if (stop_ && urgent_.empty() && background_.empty()) break;
      auto& jobs = urgent_.empty() ? background_ : urgent_;
      if (!jobs.empty()) { job = std::move(jobs.front()); jobs.pop_front(); }
    }
    const bool reconnected = reconnect();
    fill();
    if (job) {
      job();
      backend_->jobDone();
    }
    // Their waits may have consumed another queued job's wake-up.
    if (!pump(job || reconnected ? 0 : -1)) destroy(true);
  }
  destroy();
}

}  // namespace remote
