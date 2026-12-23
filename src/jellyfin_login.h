// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "jellyfin_request.h"

namespace jellyfin {

using mediabrowser::identifier;
using mediabrowser::directOrigin;

MovieTvResult<server_json::json> quickConnect(MovieTvServer&, const MovieTvClient::ShowCode&, MovieTvBrowse::Cancel);
std::optional<MovieTvError> identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel);

}  // namespace jellyfin
