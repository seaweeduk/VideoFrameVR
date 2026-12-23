// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "server_json.h"

#include <optional>

struct MovieTvOrigin;
struct MovieTvServer;

namespace jellyfin {

// Attach only the chapters and seek index belonging to this file.
void previewData(const server_json::json& detail, MovieTvPart& part);

// Complete a playable detail with its versions, ordered parts and bookmarks.
std::optional<MovieTvError> media(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const server_json::json& detail, MovieTvTitle& title,
                                  MovieTvBrowse::Cancel cancel);

}  // namespace jellyfin
