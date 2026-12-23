// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_json.h"

namespace plex {

// Validated url parameter for /photo/:/transcode, empty if unsupported.
std::string photoSource(const std::string& ref);
MovieTvResult<MovieTvPage> listPage(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvHome& home, const MovieTvQuery& query,
                                    int offset, int limit, MovieTvBrowse::Cancel cancel);
MovieTvResult<std::vector<MovieTvShelf>> search(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const MovieTvHome& home, const std::string& text,
                                               int limit, MovieTvBrowse::Cancel cancel);
void credits(MovieTvTitle& title, const server_json::json& row);

}  // namespace plex
