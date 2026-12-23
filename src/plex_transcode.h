#pragma once

#include "movietv_client.h"

namespace plex {

// One worker attempt. Only the watch owner can request a fallback.
MovieTvResult<MovieTvDelivery> negotiate(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const MovieTvTitle& title, const StreamRequest& request,
                                         const Decodes& decodes, const StreamCleanup& cleanup,
                                         MovieTvBrowse::Cancel cancel);

}  // namespace plex
