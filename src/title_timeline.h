// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "sponsorblock.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct Chapter {
  double time = 0;  // seconds
  std::string title;
};

enum class SkipMode { Floating, Bar, Automatic, Off };

struct TitleSegment {
  enum class Kind { Intro, Credits, Muted, SponsorBlock };
  Kind kind;
  double begin, end;  // title seconds, [begin, end)
  SponsorCategory category = SponsorCategory::Sponsor;  // SponsorBlock only
  SkipMode mode = SkipMode::Off;  // SponsorBlock only, chosen when deriving the intervals
};

// Times in the original title, independent of the current player input.
struct TitleTimeline {
  std::vector<Chapter> chapters;
  std::vector<TitleSegment> segments;
  std::vector<SponsorMark> sponsorMarks;
  std::optional<double> highlight;
  bool exclusiveAccess = false;
  bool offerHighlight = false;

  bool hasSponsorBlock() const { return !sponsorMarks.empty() || highlight || exclusiveAccess; }
};

// For one watch, from the original markers and the viewer's current choices.
std::shared_ptr<const TitleTimeline> sponsorTimeline(const TitleTimeline& source, const SponsorSettings& settings);

struct SkipOffer {
  TitleSegment::Kind kind;
  uint64_t generation;  // one opportunity to skip, even on a repeat viewing
  bool floating;
  SponsorCategory category = SponsorCategory::Sponsor;  // SponsorBlock only
  bool operator==(const SkipOffer& o) const {
    return kind == o.kind && generation == o.generation && floating == o.floating && category == o.category;
  }
};
