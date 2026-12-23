// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "live_edge.h"

#include <mpv/client.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <utility>

namespace {

// The cache's end can run ahead of the clock by what a read brings at once
// (an HLS segment, a burst after a silence): a few seconds. More than this
// beyond the time that passed is taken for a jump of the stream's clock, and
// so is the end going back by as much. A read that brings more at once, all
// of it contiguous, looks the same: it costs a moment of not knowing.
constexpr double kJump = 30;  // seconds
// The picture has crossed a jump once it is this close to the end the
// cache had just after it (the old clock's times were far below).
constexpr double kCross = 60;  // seconds
// The picture's time may run a little past its range's end (its last
// keyframe) while it waits for more.
constexpr double kPastRange = 10;  // seconds
// Less behind than this isn't worth going back for: an open's own wobble
// is a segment or two.
constexpr double kBehindOffered = 10;  // seconds
// The lead: the least the cache holds ahead of the picture over the first
// seconds of playing, once the open's first reads have drained (Twitch's
// 2 s segments: 1.4-3.4 s). An HLS player joins at least three segments
// from the end (RFC 8216 6.3.3), 18 s at Apple's 6 s segments. More than
// this is a server that sends faster than it airs (a burst, minutes at an
// open): what the cache holds then says nothing of the live edge.
constexpr double kSettle = 10, kLeadMost = 30;  // seconds

const mpv_node* field(const mpv_node& map, const char* key) {
  if (map.format != MPV_FORMAT_NODE_MAP) return nullptr;
  for (int i = 0; i < map.u.list->num; ++i)
    if (std::strcmp(map.u.list->keys[i], key) == 0) return &map.u.list->values[i];
  return nullptr;
}

std::optional<double> number(const mpv_node* n) {
  std::optional<double> v;
  if (n && n->format == MPV_FORMAT_DOUBLE) v = n->u.double_;
  if (n && n->format == MPV_FORMAT_INT64) v = static_cast<double>(n->u.int64);
  if (v && !std::isfinite(*v)) v.reset();
  return v;
}

}  // namespace

void LiveEdge::load(bool live, std::int64_t byteLimit) {
  stage_ = live ? decltype(stage_){Joining{}} : decltype(stage_){Off{}};
  cache_ = {};
  lastEnd_.reset();
  byteLimit_ = byteLimit;
  stoppedReading_ = false;
  position_ = 0;
  mark_ = Mark::AtLive;
  heldUnknown_ = 0;
  lastTick_.reset();
}

void LiveEdge::cacheState(const mpv_node* state, double now) {
  if (!on()) return;
  cache_ = {};
  if (state) {
    cache_.end = number(field(*state, "cache-end"));
    if (const mpv_node* ranges = field(*state, "seekable-ranges"); ranges && ranges->format == MPV_FORMAT_NODE_ARRAY)
      for (int i = 0; i < ranges->u.list->num; ++i) {
        const mpv_node& r = ranges->u.list->values[i];
        const std::optional<double> start = number(field(r, "start")), end = number(field(r, "end"));
        if (start && end && *end >= *start) cache_.ranges.push_back({*start, *end});
      }
    if (const std::optional<double> bytes = number(field(*state, "fw-bytes")))
      cache_.forwardBytes = static_cast<std::int64_t>(*bytes);
  }
  // mpv stops reading ahead there (demux.c's read_packet()). The stream goes
  // on meanwhile, and once mpv reads again it is from where it stopped: its
  // end lags the stream by however long that was, which nothing tells.
  if (!stoppedReading_ && byteLimit_ > 0 && cache_.forwardBytes >= byteLimit_) {
    stoppedReading_ = true;
    std::printf("Live stream: the cache is full, it no longer follows the stream\n");
  }
  if (!cache_.end) return;
  const std::optional<Sample> was = std::exchange(lastEnd_, Sample{*cache_.end, now});
  if (was) follow(*was, now);
  if (Settling* s = std::get_if<Settling>(&stage_); s && span()) {
    const double ahead = std::max(0.0, *cache_.end - position_);
    s->least = std::min(s->least.value_or(ahead), ahead);
  }
}

void LiveEdge::moved(double position) {
  if (!on()) return;
  position_ = position;
  if (const Jumped* j = std::get_if<Jumped>(&stage_); j && position >= j->edge - kCross) {
    stage_ = Settling{std::nullopt, std::nullopt, position};
    std::printf("Live stream: the picture crossed the jump\n");
  }
}

void LiveEdge::follow(const Sample& was, double now) {
  if (joining() || std::holds_alternative<Reset>(stage_)) return;
  const double end = *cache_.end;
  if (end < was.end - kJump) {
    stage_ = Reset{};
    std::printf("Live stream: its clock went back by %.0f s; seeks wait for a new open\n", was.end - end);
    return;
  }
  if (end <= was.end + (now - was.at) + kJump) return;
  stage_ = Jumped{end};
  std::printf("Live stream: its clock jumped ahead by %.0f s\n", end - was.end);
}

void LiveEdge::tick(double now, bool playing, bool paused) {
  if (!on()) return;
  const double elapsed = lastTick_ ? std::max(0.0, now - *lastTick_) : 0;
  lastTick_ = now;
  if (joining() && playing) stage_ = Settling{};
  if (Settling* s = std::get_if<Settling>(&stage_)) {
    if (!s->since) s->since = now;
    if (s->least && now - *s->since >= kSettle) {
      const double least = *s->least;
      stage_ = Following{least <= kLeadMost ? std::optional(least) : std::nullopt, s->floor};
      std::printf("Live stream: the cache holds %.1f s ahead of the picture%s\n", least,
                  least <= kLeadMost ? "" : ", more than a live stream's: how far behind it plays isn't known");
    }
  }
  const Mark was = mark_;
  if (const std::optional<double> b = behind()) {
    heldUnknown_ = 0;
    mark_ = *b >= kBehindOffered ? Mark::Behind : Mark::AtLive;
  } else {
    if (paused && playing) heldUnknown_ += elapsed;
    if (stoppedReading_ || heldUnknown_ >= kBehindOffered) mark_ = Mark::Behind;
  }
  if (mark_ != was) std::printf("Live stream: %s\n", atLive() ? "at live" : "behind live");
}

std::optional<LiveEdge::Span> LiveEdge::span() const {
  Floor floor;
  if (const Following* f = std::get_if<Following>(&stage_)) floor = f->floor;
  else if (const Settling* s = std::get_if<Settling>(&stage_)) floor = s->floor;
  else return std::nullopt;
  if (!cache_.end) return std::nullopt;
  // The one range that holds the picture now: of two, it can't tell which
  // its clock is.
  const Span* holds = nullptr;
  for (const Span& r : cache_.ranges) {
    if (r.start > position_ || position_ > r.end + kPastRange) continue;
    if (holds) return std::nullopt;
    holds = &r;
  }
  if (!holds) return std::nullopt;
  const Span s{std::max({holds->start, 0.0, floor.value_or(0.0)}), std::min(holds->end, *cache_.end)};
  if (s.end <= s.start) return std::nullopt;
  return s;
}

std::optional<double> LiveEdge::behind() const {
  const Following* f = std::get_if<Following>(&stage_);
  if (!f || !f->lead || stoppedReading_ || !span()) return std::nullopt;
  return std::max(0.0, *cache_.end - position_ - *f->lead);
}

std::optional<double> LiveEdge::livePoint() const {
  const Following* f = std::get_if<Following>(&stage_);
  const std::optional<Span> s = span();
  if (!f || !f->lead || stoppedReading_ || !s) return std::nullopt;
  const double point = *cache_.end - *f->lead;
  if (point < s->start || point > s->end) return std::nullopt;
  return point;
}

std::optional<double> LiveEdge::clamp(double to, double position) const {
  const std::optional<Span> s = span();
  if (!s) return std::nullopt;
  double most = s->end;
  if (const std::optional<double> live = livePoint()) most = std::min(most, std::max(position, *live));
  return std::clamp(to, s->start, std::max(s->start, most));
}
