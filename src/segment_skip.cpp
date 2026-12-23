// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "segment_skip.h"

#include <algorithm>

namespace {

// A Relay section can extend beyond the recording. At the end leave a
// playable tail so Play from pause reaches EOF through normal playback.
double target(const TitleSegment& segment, double duration) {
  return duration > 0 && segment.end >= duration ? duration - 0.1 : segment.end;
}

// mpv can report the exact seek target, then settle on a frame up to
// 5 ms earlier. Don't offer another skip that lands on the same frame.
bool available(const TitleSegment& segment, double position, double duration) {
  if (duration > 0 && segment.end > duration && segment.kind != TitleSegment::Kind::Muted &&
      segment.kind != TitleSegment::Kind::SponsorBlock) return false;
  return segment.begin <= position && position < target(segment, duration) - 0.005;
}

std::optional<TitleSegment> at(const TitleTimeline& timeline, SegmentSkip::Frame frame) {
  const auto& marks = timeline.segments;
  auto it = std::upper_bound(marks.begin(), marks.end(), frame.position,
                             [](double t, const TitleSegment& s) { return t < s.begin; });
  if (it == marks.begin()) return {};
  --it;
  if (!available(*it, frame.position, frame.duration)) return {};
  return *it;
}

}  // namespace

void SegmentSkip::reset() {
  state_ = Opening{};
  skipped_.clear();
}

void SegmentSkip::resuming() {
  if (std::holds_alternative<Opening>(state_)) state_ = Resuming{};
}

void SegmentSkip::seeked() { state_ = Seeking{}; }

void SegmentSkip::hide() {
  if (auto* watch = std::get_if<Watching>(&state_)) {
    watch->segment.reset();
    watch->highlight.reset();
  }
}

std::optional<double> SegmentSkip::update(const TitleTimeline& timeline, Frame frame) {
  // A paused landing can settle just before the target. Keep the original
  // interval taken until we leave it or the viewer seeks again.
  const auto* taken = std::get_if<Taken>(&state_);
  if (taken && taken->segment.begin <= frame.position && frame.position < taken->segment.end) return {};
  const auto segment = at(timeline, frame);
  const auto* last = std::get_if<Watching>(&state_);
  const bool opening = std::holds_alternative<Opening>(state_) ||
                       (taken && taken->opening && frame.position >= taken->segment.end);
  const bool entered = segment && (opening || (last && last->position < segment->begin) ||
                                   (taken && taken->segment.end <= segment->begin));
  if (entered && frame.advancing && mode(*segment) == SkipMode::Automatic && !skipped_.count(segment->begin))
    return take(*segment, frame.duration, opening);

  Watching watch{frame.position, frame.duration, segment, {}};
  if (segment) {
    if (!last || !last->segment || last->segment->begin != segment->begin) ++generation_;
  } else if (timeline.offerHighlight && timeline.highlight && frame.position < *timeline.highlight &&
             *timeline.highlight < frame.duration) {
    // Start at the first settled position after any opening skip. Pauses
    // and buffering don't spend any of the eight seconds of title time.
    if (opening || std::holds_alternative<Resuming>(state_)) {
      watch.highlight = Highlight{*timeline.highlight, frame.position + 8};
      ++generation_;
    } else if (last && last->highlight && frame.position < last->highlight->until) {
      watch.highlight = last->highlight;
    }
  }
  state_ = watch;
  return {};
}

std::optional<SkipOffer> SegmentSkip::offer(double position) const {
  const auto* watch = std::get_if<Watching>(&state_);
  if (!watch) return {};
  if (watch->highlight && position < watch->highlight->target && position < watch->highlight->until)
    return SkipOffer{TitleSegment::Kind::SponsorBlock, generation_, true, SponsorCategory::Highlight};
  if (!watch->segment || !available(*watch->segment, position, watch->duration)) return {};
  const auto& segment = *watch->segment;
  const auto choice = mode(segment);
  if (choice == SkipMode::Off) return {};
  return SkipOffer{segment.kind, generation_, choice == SkipMode::Floating, segment.category};
}

std::optional<double> SegmentSkip::click(uint64_t generation, double position) {
  if (generation != generation_ || !offer(position)) return {};
  const auto& watch = std::get<Watching>(state_);
  if (watch.highlight) {
    const double point = watch.highlight->target;
    seeked();
    return point;
  }
  return take(*watch.segment, watch.duration);
}

double SegmentSkip::take(TitleSegment segment, double duration, bool opening) {
  skipped_.insert(segment.begin);
  state_ = Taken{segment, opening};
  return target(segment, duration);
}
