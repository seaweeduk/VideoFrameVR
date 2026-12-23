// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "server_json.h"

struct MovieTvOrigin;
struct MovieTvServer;

namespace emby {

void previewData(const server_json::json& source, MovieTvPart& part);

std::optional<MovieTvError> media(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const server_json::json& detail, MovieTvTitle& title,
                                  MovieTvBrowse::Cancel cancel);

}  // namespace emby
