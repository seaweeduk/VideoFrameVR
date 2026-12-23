// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_json.h"

namespace plex {

// The caller appends the container window. Only the first window asks for Meta.
MovieTvResult<std::string> libraryPath(const MovieTvLibrary& library, const MovieTvQuery& query, int offset);
void describe(MovieTvPage& page, const server_json::json& container, const MovieTvLibrary& library);

MovieTvResult<std::vector<MovieTvLetter>> letters(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const MovieTvQuery& query,
                                                  MovieTvBrowse::Cancel cancel);
MovieTvResult<std::vector<MovieTvChoice>> choices(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const MovieTvQuery& query,
                                                  const std::string& filter, MovieTvBrowse::Cancel cancel);

}  // namespace plex
