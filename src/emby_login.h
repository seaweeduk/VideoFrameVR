// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "emby_request.h"

namespace emby {

using mediabrowser::identifier;
using mediabrowser::directOrigin;
using mediabrowser::serverName;

std::optional<MovieTvError> identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel);
MovieTvResult<server_json::json> viewerPolicy(const MovieTvServer& server, const MovieTvOrigin& origin,
                                              MovieTvBrowse::Cancel cancel, std::string* loginName = nullptr);

}  // namespace emby
