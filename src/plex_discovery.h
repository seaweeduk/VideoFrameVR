#pragma once

#include "movietv_client.h"

namespace plex {

std::vector<MovieTvClient::Found> discover(MovieTvBrowse::Cancel cancel);

}  // namespace plex
