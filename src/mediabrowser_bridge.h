// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace mediabrowser {

// Only the validated paths stay on the reader. The player sees the
// generated playlist and its local, numbered segments.
struct Vod {
  std::string playlist;
  std::vector<std::string> segments;
};

MovieTvResult<MovieTvDelivery::Hls> prepareBridge(
    server_http::Candidate at, std::string unverifiedHost, std::string stopPath,
    const StreamCleanup& cleanup, MovieTvBrowse::Cancel cancel,
    const std::function<MovieTvResult<StreamOutput>(const server_http::Candidate&, Vod&)>& prepare);

}  // namespace mediabrowser
