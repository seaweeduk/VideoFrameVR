// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"

// A shuffled round starts at a playlist occurrence, or at an episode in
// the season it was opened from. A zero seed keeps the server's order.
struct MovieTvOrder {
  uint64_t seed = 0;
  int position = 0;
  std::string season, episode;
  int number = 0;
};

// Blocking, on the playback worker. An empty result means a step past
// either end of the show. A missing starting episode or season is an error.
// On success, list follows the destination even across a season boundary.
MovieTvResult<std::optional<MovieTvItem>> movieTvNeighbor(const MovieTvBrowse& browse,
                                                         const MovieTvItem& episode,
                                                         std::optional<MovieTvEpisodeList>& list, int steps,
                                                         MovieTvBrowse::Cancel cancel, const MovieTvOrder& order = {});
