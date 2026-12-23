#include "segment_skip.h"

#include <algorithm>

namespace {

// A muted block can extend beyond the recording. At the end leave a
// playable tail so Play from pause reaches EOF through normal playback.
double target(const TitleSegment& segment, double duration) {
  return duration > 0 && segment.end >= duration ? duration - 0.1 : segment.end;
}

// mpv can report the exact seek target, then settle on a frame up to
// 5 ms earlier. Don't offer another skip that lands on the same frame.
bool available(const TitleSegment& segment, double position, double duration) {
  if (duration > 0 && segment.end > duration && segment.kind != TitleSegment::Kind::Muted) return false;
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

void SegmentSkip::seeked() { state_ = Seeking{}; }

void SegmentSkip::hide() {
  if (auto* watch = std::get_if<Watching>(&state_)) watch->segment.reset();
}

std::optional<double> SegmentSkip::update(const TitleTimeline& timeline, Frame frame) {
  // A paused landing can settle just before the target. Keep the original
  // interval taken until we leave it or the viewer seeks again.
  if (const auto* taken = std::get_if<Taken>(&state_)) {
    if (taken->segment.begin <= frame.position && frame.position < taken->segment.end) return {};
  }
  const auto segment = at(timeline, frame);
  const auto* last = std::get_if<Watching>(&state_);
  const bool entered = segment && (std::holds_alternative<Opening>(state_) ||
                                    (last && last->position < segment->begin));
  if (segment && (!last || !last->segment || last->segment->begin != segment->begin)) ++generation_;
  state_ = Watching{frame.position, frame.duration, segment};
  if (entered && frame.advancing && mode_(segment->kind) == SkipMode::Automatic && !skipped_.count(segment->begin))
    return take(*segment, frame.duration);
  return {};
}

std::optional<SkipOffer> SegmentSkip::offer(double position) const {
  const auto* watch = std::get_if<Watching>(&state_);
  if (!watch || !watch->segment || !available(*watch->segment, position, watch->duration)) return {};
  const auto kind = watch->segment->kind;
  const auto mode = mode_(kind);
  if (mode == SkipMode::Off) return {};
  return SkipOffer{kind, generation_, mode == SkipMode::Floating};
}

std::optional<double> SegmentSkip::click(uint64_t generation, double position) {
  if (generation != generation_ || !offer(position)) return {};
  const auto& watch = std::get<Watching>(state_);
  return take(*watch.segment, watch.duration);
}

double SegmentSkip::take(TitleSegment segment, double duration) {
  skipped_.insert(segment.begin);
  state_ = Taken{segment};
  return target(segment, duration);
}
