// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "server_preview.h"

#include "cairo_canvas.h"
#include "playback_state.h"
#include "stream_provider.h"
#include "thread_priority.h"

#include <cairo.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::chrono::milliseconds kInterval{200};  // even with no known image cadence
constexpr size_t kCacheBytes = 8u << 20;
constexpr size_t kMaxCells = 128;  // also bound lookups for very small pictures
}  // namespace

// A new object for every demand, even at the same time in a reopened
// input. Only its owner can take the result, and only after publication.
struct ServerPreview::Request {
  std::shared_ptr<const MovieTvPreview> reader;
  size_t part;
  int64_t ms;
  std::atomic<bool> cancel{false};
  std::atomic<Clock::time_point> replaceAt{Clock::time_point{}};
  MovieTvPreview::Result result;
  std::atomic<bool> ready{false};
};

struct ServerPreview::Worker {
  std::mutex mutex;
  std::condition_variable wake;
  std::shared_ptr<Request> next;
  enum class State { Running, Quitting, Stopped };
  State state = State::Running;

  void run() {
    runInBackground(Background::Decoding);
    Clock::time_point earliest{};
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
      wake.wait(lock, [&] { return next || state != State::Running; });
      if (wake.wait_until(lock, earliest, [&] { return state != State::Running; })) break;
      auto job = std::move(next);
      lock.unlock();
      if (!job->cancel) {
        earliest = Clock::now() + kInterval;
        job->replaceAt = earliest;
        job->result = job->reader->read(job->part, job->ms, job->cancel);
        job->ready = true;
      }
      job.reset();
      lock.lock();
    }
    state = State::Stopped;
    wake.notify_all();
  }
};

ServerPreview::ServerPreview(Uploader& uploader, double steady)
    : uploader_(uploader), steady_(steady) {}

ServerPreview::~ServerPreview() {
  if (!worker_) return;
  cancel();
  std::unique_lock<std::mutex> lock(worker_->mutex);
  worker_->state = Worker::State::Quitting;
  worker_->wake.notify_one();
  const bool stopped = worker_->wake.wait_for(lock, std::chrono::milliseconds(500), [&] {
    return worker_->state == Worker::State::Stopped;
  });
  lock.unlock();
  if (stopped) thread_.join();
  else thread_.detach();  // the reader and its request can outlive the frame loop
}

void ServerPreview::bind(std::shared_ptr<const MovieTvPreview> reader,
                         std::optional<PlayerLoad::Part> part) {
  hide();
  if (reader_ != reader) {
    reader_ = std::move(reader);
    cells_.clear();
    bytes_ = 0;
    missing_.assign(reader_ ? reader_->version->parts.size() : 0, false);
  }
  span_ = part;
  duration_ = 0;
  joined_ = reader_ && !part && reader_->version->parts.size() > 1;
  part_ = reader_ && part ? streamPart(*reader_->version, part->begin) : 0;
}

bool ServerPreview::indexed() const {
  return reader_ && !missing_[part_] && !reader_->version->parts[part_].previewIndex.empty();
}

void ServerPreview::cancel() {
  if (request_) request_->cancel = true;
  request_.reset();
}

void ServerPreview::hide() {
  cancel();
  stage_ = Stage::Hidden;
  pace_.reset();
}

bool ServerPreview::Cell::covers(size_t index, int64_t ms) const {
  return part == index && picture.beginMs <= ms && ms < picture.endMs;
}

void ServerPreview::point(double seconds, double fraction) {
  if (!indexed() || !(duration_ > 0) || !std::isfinite(seconds) ||
      (span_ && !span_->contains(seconds, duration_))) {
    hide();
    return;
  }
  const double local = seconds - (span_ ? span_->begin : 0);
  const double length = reader_->version->parts[part_].duration;
  const double limit = length > 0 ? length : duration_;
  if (!(limit < std::numeric_limits<int64_t>::max() / 1000)) {
    hide();
    return;
  }
  const auto last = std::max<int64_t>(0, std::llround(limit * 1000) - 1);
  const int64_t ms = std::min<int64_t>(std::llround(std::clamp(local, 0.0, limit) * 1000), last);
  const auto now = Clock::now();
  const bool worth = pace_.update(
      {std::chrono::duration<double>(now.time_since_epoch()).count(), fraction, steady_, busy()});
  const bool first = stage_ == Stage::Hidden;
  if (first || target_ != ms) {
    target_ = ms;
    targetAt_ = now;
    if (stage_ == Stage::Shown && cells_.front().covers(part_, ms)) return;
    const auto hit = std::find_if(cells_.begin(), cells_.end(),
                                  [&](const Cell& c) { return c.covers(part_, ms); });
    if (hit != cells_.end()) {
      cancel();
      cells_.splice(cells_.begin(), cells_, hit);
      stage_ = Stage::Cached;
      return;
    }
    if (!request_) stage_ = Stage::Waiting;
  }
  if (request_ && request_->ms != ms) {
    // Only the reply tells us the cell's bounds. Give a read in progress
    // until the next possible start to cover the new point too. A queued
    // target can be replaced immediately.
    if (now < request_->replaceAt.load() || request_->ready) return;
    cancel();
    stage_ = Stage::Waiting;
  }
  if (stage_ != Stage::Waiting) return;
  // A reader giving only exact offsets cannot follow a moving pointer.
  // Wait for it to pause rather than spend the budget on unseen pictures.
  if (!first && !cells_.empty() && cells_.front().part == part_) {
    const auto& p = cells_.front().picture;
    if (p.endMs - p.beginMs == 1 && now - targetAt_ < std::chrono::milliseconds(50)) return;
  }
  // Even if the pacing window has too few samples, serve the final target.
  if (first || worth || now - targetAt_ >= kInterval) {
    ask();
    pace_.asked(fraction);
  }
}

void ServerPreview::ask() {
  if (!worker_) {
    worker_ = std::make_shared<Worker>();
    thread_ = std::thread([worker = worker_] { worker->run(); });
  }
  request_ = std::make_shared<Request>();
  request_->reader = reader_;
  request_->part = part_;
  request_->ms = target_;
  stage_ = Stage::Requested;
  {
    std::lock_guard<std::mutex> lock(worker_->mutex);
    worker_->next = request_;
  }
  worker_->wake.notify_one();
}

void ServerPreview::take() {
  if (!request_ || !request_->ready) return;
  auto job = std::move(request_);
  stage_ = job->ms == target_ ? Stage::Failed : Stage::Waiting;
  // A transport error is not a missing index. Wait for renewed demand.
  auto* result = std::get_if<std::optional<MovieTvPreview::Image>>(&job->result);
  if (!result) return;
  if (!*result) {
    missing_[part_] = true;
    stage_ = Stage::Failed;
    return;
  }
  Cell cell{part_, std::move(**result)};
  const auto& p = cell.picture;
  if (!cell.covers(part_, job->ms) || p.beginMs < 0 || p.width <= 0 || p.height <= 0 ||
      p.pixels.size() != size_t(p.width) * p.height || p.pixels.size() > 1280u * 1280 ||
      p.pixels.capacity() > kCacheBytes / sizeof(uint32_t))
    return;
  bytes_ += p.pixels.capacity() * sizeof(uint32_t);
  cells_.push_front(std::move(cell));
  while (bytes_ > kCacheBytes || cells_.size() > kMaxCells) {
    bytes_ -= cells_.back().picture.pixels.capacity() * sizeof(uint32_t);
    cells_.pop_back();
  }
  // Keep a crossed cell for the return sweep, but only upload the one
  // under the pointer now.
  if (cells_.front().covers(part_, target_)) stage_ = Stage::Cached;
}

void ServerPreview::update(const PlaybackState& playback) {
  duration_ = playback.duration;
  if (joined_ && (!span_ || !span_->contains(playback.position, duration_))) {
    // A joined stream can cross a file boundary without a new player load.
    const size_t index = streamPart(*reader_->version, playback.position);
    if (index != part_ || !span_) {
      hide();
      part_ = index;
      span_ = streamPartSpan(*reader_->version, part_);
    }
  }
  take();
  if (stage_ == Stage::Cached) upload();
  else if (stage_ == Stage::Shown && canvas_->takeLost()) canvas_->upload();
}

void ServerPreview::upload() {
  const auto& p = cells_.front().picture;
  if (!canvas_ || canvas_->width() != p.width || canvas_->height() != p.height) {
    auto canvas = std::make_unique<CairoCanvas>();
    if (!canvas->init(uploader_, p.width, p.height)) {
      stage_ = Stage::Failed;
      return;
    }
    canvas_ = std::move(canvas);
  }
  auto* surface = canvas_->surface();
  cairo_surface_flush(surface);
  auto* rows = cairo_image_surface_get_data(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  for (int y = 0; y < p.height; ++y)
    std::memcpy(rows + size_t(y) * stride, p.pixels.data() + size_t(y) * p.width,
                size_t(p.width) * sizeof(uint32_t));
  cairo_surface_mark_dirty(surface);
  canvas_->upload();
  stage_ = Stage::Shown;
}

PreviewSource::State ServerPreview::state() const {
  if (stage_ == Stage::Hidden || stage_ == Stage::Failed) return State::Unavailable;
  return image() ? State::Ready : State::Loading;
}

const Texture* ServerPreview::image() const {
  return stage_ == Stage::Shown && cells_.front().covers(part_, target_) ? canvas_->texture() : nullptr;
}

int ServerPreview::width() const { return canvas_ ? canvas_->width() : 0; }
int ServerPreview::height() const { return canvas_ ? canvas_->height() : 0; }
