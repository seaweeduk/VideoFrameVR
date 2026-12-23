// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

struct mpv_node;

// VideoPlayer's live stream (OpenRequest::live): where mpv's cache can seek
// around the picture, where Go to live seeks, how far behind the picture
// plays, and whether it is at live. mpv's times are the stream's own clock,
// which has no length and can jump: an ad break spliced in moves it on by
// hours, a stream that starts again takes it back. mpv's cache knows what
// it has read, never where a new open would join, so every inference here
// only takes away: what it can't tell it withholds, and Go to live opens
// the stream again.
//
// Its lifecycle: off for anything not live; joining until the first frame;
// settling while it learns how much the cache holds ahead of the picture
// as it plays (its lead); then following the cache, with that lead or,
// when that was more than a live stream's, none; or, once the cache's
// clock has jumped ahead of the picture's, waiting for the picture to
// cross, and settling again; or, once the clock went back, reset, which
// only a new load ends. Apart from it:
// whether the cache still follows the stream (it stops for good at mpv's
// byte limit) and whether the picture is at live. Same thread as
// VideoPlayer.
class LiveEdge {
 public:
  // Seconds of the stream's clock.
  struct Span {
    double start = 0, end = 0;
  };

  // A new file, live or not; an open of the same one again joins anew.
  // `byteLimit`: mpv's demuxer-max-bytes, where its reading ahead stops.
  void load(bool live, std::int64_t byteLimit);
  void stop() { stage_ = Off{}; }
  bool on() const { return !std::holds_alternative<Off>(stage_); }
  // Loaded, its first frame not shown yet: where it plays isn't known.
  bool joining() const { return std::holds_alternative<Joining>(stage_); }

  // mpv's demuxer-cache-state of the loaded file (observed only while a
  // live stream is loaded), null while mpv has none, at `now` (steady
  // seconds). Each replaces the last.
  void cacheState(const mpv_node* state, double now);
  // time-pos.
  void moved(double position);
  // Each frame: `playing`, its first frame is shown; `paused`, the picture
  // is held.
  void tick(double now, bool playing, bool paused);

  // What a seek can go to around the picture now: the one cached range that
  // holds it, up to the cache's end, from the crossing of the last jump on,
  // never below 0 (mpv counts a negative time from the end); none while
  // not known.
  std::optional<Span> span() const;
  // Seconds behind where the open had it play: how much more the cache
  // holds ahead of the picture than just after the open did. An estimate
  // from what mpv has read, so only while that follows the stream with no
  // jump in between; none otherwise.
  std::optional<double> behind() const;
  // At live, else Go to live is offered: behind by 10 s or more, the cache
  // no longer following the stream, or held for 10 s while how far behind
  // wasn't known. Only a new load or a known distance under 10 s makes it
  // at live again: an unknown moment changes nothing.
  bool atLive() const { return mark_ == Mark::AtLive; }
  // Where Go to live seeks: the cache's end less the lead, while behind()
  // is known and that is inside span(). None otherwise: an open goes there.
  std::optional<double> livePoint() const;
  // Where a seek to `to` from `position` may go: inside the span, and
  // forward no further than the live point (nowhere while unknown).
  std::optional<double> clamp(double to, double position) const;

 private:
  struct Off {};
  struct Joining {};
  // The picture's time where it crossed the last jump: the range from
  // before it holds the old clock's times.
  using Floor = std::optional<double>;
  // The first seconds of playing, from its first frame or the crossing of
  // a jump: the lead is the least the cache held ahead of the picture over
  // them.
  struct Settling {
    std::optional<double> since;  // steady seconds, from the next tick()
    std::optional<double> least;
    Floor floor;
  };
  struct Following {
    std::optional<double> lead;  // none: more than a live stream's
    Floor floor;
  };
  struct Jumped {
    double edge = 0;  // the cache's end just after the jump
  };
  // The clock went back. mpv keeps the old clock's range beside the new
  // one's times, and its position can't say which clock it is on.
  struct Reset {};
  std::variant<Off, Joining, Settling, Following, Jumped, Reset> stage_;

  struct Cache {
    std::optional<double> end;  // how far it has read
    std::vector<Span> ranges;   // what it can seek in
    std::int64_t forwardBytes = 0;
  };
  Cache cache_;
  // The last cache end there was, and when: a jump is measured from it.
  struct Sample {
    double end = 0, at = 0;
  };
  std::optional<Sample> lastEnd_;
  std::int64_t byteLimit_ = 0;
  bool stoppedReading_ = false;  // reached byteLimit_: its end lags from then on
  double position_ = 0;

  enum class Mark { AtLive, Behind };
  Mark mark_ = Mark::AtLive;
  double heldUnknown_ = 0;  // seconds held while behind() was unknown
  std::optional<double> lastTick_;

  // The cache's end moved further than the stream can in the time between:
  // the clock jumped.
  void follow(const Sample& was, double now);
};
