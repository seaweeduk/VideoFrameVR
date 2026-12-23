// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace plex {

std::vector<MovieTvClient::Found> discover(MovieTvBrowse::Cancel cancel);

}  // namespace plex
