#pragma once

#include "movietv_neighbor.h"
#include "open_request.h"
#include "playback_reporter.h"

struct MovieTvPreview;

// Kept with this open. Neither stepping nor reporting reads the current
// menu page, which can already belong to another account.
struct MovieTvPlayback {
  using Neighbor = MovieTvResult<std::optional<OpenRequest>>;
  MovieTvOrder occurrence;
  std::function<Neighbor(int steps, MovieTvBrowse::Cancel, const MovieTvOrder&)> neighbor;
  PlaybackReporter::Sink report;
  PlaybackReporter::Checkpoint checkpoint;
  std::shared_ptr<const MovieTvPreview> preview;
};
