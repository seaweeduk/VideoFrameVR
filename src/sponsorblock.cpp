// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "title_timeline.h"

#include <algorithm>
#include <tuple>

namespace {

// Both lists are in title order. Each lower-priority section can offer
// only the parts still uncovered, never extending another skip's target.
void fillGaps(std::vector<TitleSegment>& fixed, const std::vector<TitleSegment>& sections) {
  if (sections.empty()) return;
  std::vector<TitleSegment> result;
  result.reserve(fixed.size() + sections.size());
  auto next = fixed.begin();
  for (auto section : sections) {
    if (!result.empty()) section.begin = std::max(section.begin, result.back().end);
    while (next != fixed.end() && next->begin < section.end) {
      if (section.begin < next->begin) {
        auto left = section;
        left.end = next->begin;
        result.push_back(left);
      }
      section.begin = std::max(section.begin, next->end);
      result.push_back(*next++);
    }
    if (section.begin < section.end) result.push_back(section);
  }
  result.insert(result.end(), next, fixed.end());
  fixed = std::move(result);
}

}  // namespace

std::shared_ptr<const TitleTimeline> sponsorTimeline(const TitleTimeline& source, const SponsorSettings& settings) {
  auto timeline = std::make_shared<TitleTimeline>();
  timeline->chapters = source.chapters;
  timeline->segments = source.segments;
  if (!settings.enabled) return timeline;

  const auto highlight = settings.choice(SponsorCategory::Highlight);
  if (highlight != SponsorChoice::Off) timeline->highlight = source.highlight;
  timeline->offerHighlight = timeline->highlight && highlight == SponsorChoice::Floating;
  timeline->exclusiveAccess =
      source.exclusiveAccess && settings.choice(SponsorCategory::ExclusiveAccess) != SponsorChoice::Off;
  auto& marks = timeline->sponsorMarks;
  for (const auto& mark : source.sponsorMarks)
    if (settings.choice(mark.category) != SponsorChoice::Off) marks.push_back(mark);
  std::sort(marks.begin(), marks.end(), [](const auto& a, const auto& b) {
    return std::tie(a.begin, a.end, a.category) < std::tie(b.begin, b.end, b.category);
  });

  std::vector<TitleSegment> automatic, manual;
  for (const auto& mark : marks) {
    TitleSegment segment{TitleSegment::Kind::SponsorBlock, mark.begin, mark.end, mark.category};
    const auto choice = settings.choice(mark.category);
    switch (choice) {
      case SponsorChoice::Automatic:
        segment.mode = SkipMode::Automatic;
        if (automatic.empty() || mark.begin > automatic.back().end) automatic.push_back(segment);
        else automatic.back().end = std::max(automatic.back().end, mark.end);
        break;
      case SponsorChoice::Floating:
      case SponsorChoice::Bar:
        segment.mode = choice == SponsorChoice::Floating ? SkipMode::Floating : SkipMode::Bar;
        manual.push_back(segment);
        break;
      case SponsorChoice::Off:
      case SponsorChoice::Show:
        break;
    }
  }
  fillGaps(timeline->segments, automatic);
  fillGaps(timeline->segments, manual);
  return timeline;
}
