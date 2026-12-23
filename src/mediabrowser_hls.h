// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace mediabrowser {

enum class PlaybackProtocol { Jellyfin, Emby };

// One negotiated file. The master URL is for the resolver worker only.
struct HlsRequest {
  std::string master, item, source, session;
  std::optional<int> audioIndex;
  StreamMode mode;
  int maxWidth, maxHeight, maxKbps;
  double duration;
  PlaybackProtocol protocol;
  bool offerHevc = false;
  std::string avcProfiles = {};

  const char* videoCodecs() const { return offerHevc ? "hevc,h264" : "h264"; }
};

MovieTvResult<MovieTvDelivery::Hls> startHls(
    const MovieTvServer& server, const server_http::Candidate& at,
    const HlsRequest& input, const StreamCleanup& cleanup,
    MovieTvBrowse::Cancel cancel);

}  // namespace mediabrowser
