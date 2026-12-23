// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace plex {

MovieTvResult<MovieTvPage> page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                const MovieTvHome& home, const MovieTvQuery& query,
                                int offset, int limit, MovieTvBrowse::Cancel cancel);
MovieTvResult<MovieTvTitle> title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const MovieTvHome& home, const std::string& id, MovieTvBrowse::Cancel cancel);

}  // namespace plex
