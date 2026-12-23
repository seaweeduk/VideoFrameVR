#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Chapter {
  double time = 0;  // seconds
  std::string title;
};

struct MovieTvSegment {
  enum class Kind { Intro, Credits };
  Kind kind;
  double begin, end;  // title seconds, [begin, end)
};

// Times in the original title, independent of the current player input.
struct TitleTimeline {
  std::vector<Chapter> chapters;
  std::vector<MovieTvSegment> segments;
};

struct SkipOffer {
  MovieTvSegment::Kind kind;
  uint64_t generation;  // one opportunity to skip, even on a repeat viewing
  bool operator==(const SkipOffer& o) const { return kind == o.kind && generation == o.generation; }
};
