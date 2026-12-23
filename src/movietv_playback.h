// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_neighbor.h"
#include "open_request.h"
#include "playback_reporter.h"

struct MovieTvPreview;

// Snapshot from the opening worker. Only a connected row with this
// account's serverId and service can supply pictures or handle actions.
struct MovieTvAbout {
  std::string serverId;
  MovieTvTitle title;
  std::string versionId;
  std::string service;
  std::string itemId;  // physical item for versionId, which can differ from title.item.id
  bool offline = false;  // playing a saved copy, even if connected
  std::string offlinePoster;  // local asset path, separate from server image references
  bool offlineOnly = false;  // opened without server detail; no verified rating target
};

// Kept with this open. Neither stepping nor reporting reads the current
// menu page, which can already belong to another account.
struct MovieTvPlayback {
  using Neighbor = MovieTvResult<std::optional<OpenRequest>>;
  MovieTvOrder occurrence;
  std::function<Neighbor(int steps, MovieTvBrowse::Cancel, const MovieTvOrder&)> neighbor;
  PlaybackReporter::Sink report;
  PlaybackReporter::Checkpoint checkpoint;
  std::shared_ptr<const MovieTvPreview> preview;
  std::shared_ptr<const MovieTvAbout> about;
};
