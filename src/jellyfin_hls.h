#pragma once

#include "movietv_client.h"

namespace jellyfin {

// One negotiated file. The master URL is for the resolver worker only.
struct HlsRequest {
  std::string master, item, source, session;
  std::optional<int> audioIndex;
  StreamMode mode;
  int maxWidth, maxHeight, maxKbps;
  double duration;
  bool offerHevc = false;
  std::string avcProfiles = {};

  const char* videoCodecs() const { return offerHevc ? "hevc,h264" : "h264"; }
};

MovieTvResult<MovieTvDelivery::Hls> startHls(
    const MovieTvServer& server, const MovieTvOrigin& origin,
    const HlsRequest& input, const StreamCleanup& cleanup,
    MovieTvBrowse::Cancel cancel);

}  // namespace jellyfin
