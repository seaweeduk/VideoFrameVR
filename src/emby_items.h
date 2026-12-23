// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_items.h"

struct MovieTvServer;

namespace emby {
using mediabrowser::key;
using mediabrowser::kMaxFileSeconds;
using mediabrowser::credit;
using mediabrowser::fileBookmark;
MovieTvResult<MovieTvItem> item(const server_json::json& detail);
bool canDelete(const MovieTvServer&, const server_json::json& detail);
}  // namespace emby
