// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace plex {

class Tunnel;

inline constexpr char kUniversal[] = "/video/:/transcode/universal/";

struct HlsRequest {
  std::string session, query;
  std::vector<std::string> headers;
  MovieTvDelivery::Hls::Scope scope = MovieTvDelivery::Hls::Scope::Part;
  int hardKbps = 0;
  std::shared_ptr<Tunnel> tunnel;
};

struct HlsDecision {
  StreamOutput output;
  std::string videoCodec;
  double maxFps;
};

MovieTvResult<MovieTvDelivery::Hls> startHls(const MovieTvServer& server, const MovieTvOrigin& origin,
                                             const HlsRequest& input, const HlsDecision& decision,
                                             const MovieTvVersion& version, size_t part,
                                             const StreamCleanup& cleanup, MovieTvBrowse::Cancel cancel);

}  // namespace plex
