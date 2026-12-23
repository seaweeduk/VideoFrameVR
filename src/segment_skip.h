// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "title_timeline.h"

#include <functional>
#include <optional>
#include <set>
#include <utility>
#include <variant>

// One watch, including replacement inputs. Only settled title positions
// reach update(), so a seek stays a seek through buffering and retries.
class SegmentSkip {
 public:
  using Mode = std::function<SkipMode(TitleSegment::Kind)>;
  explicit SegmentSkip(Mode mode) : mode_(std::move(mode)) {}
  void reset();
  void resuming();
  void seeked();
  void hide();

  struct Frame {
    double position, duration;
    bool advancing;  // playing normally, outside a loop
  };
  // A target here means automatic. A manual skip takes the same path
  // after checking the offer against the button the user pressed.
  std::optional<double> update(const TitleTimeline& timeline, Frame frame);
  std::optional<SkipOffer> offer(double position) const;
  std::optional<double> click(uint64_t generation, double position);

 private:
  struct Opening {};
  struct Resuming {};
  struct Seeking {};
  struct Highlight {
    double target, until;
  };
  struct Watching {
    double position, duration;
    std::optional<TitleSegment> segment;
    std::optional<Highlight> highlight;
  };
  struct Taken {
    TitleSegment segment;
    bool opening;  // an automatic skip before the first highlight opportunity
  };
  std::variant<Opening, Resuming, Seeking, Watching, Taken> state_;
  Mode mode_;
  SkipMode mode(const TitleSegment& s) const {
    return s.kind == TitleSegment::Kind::SponsorBlock ? s.mode : mode_(s.kind);
  }
  uint64_t generation_ = 0;  // survives changing titles
  std::set<double> skipped_;  // starts are unique in the title's sorted, disjoint intervals
  double take(TitleSegment segment, double duration, bool opening = false);
};
