// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_items.h"

struct MovieTvServer;

namespace jellyfin {
using mediabrowser::key;
using mediabrowser::kMaxFileSeconds;
using mediabrowser::credit;
MovieTvResult<MovieTvItem> item(const server_json::json& detail);
// Only an item's own detail can offer deletion. Review checks its parents on demand.
bool canDelete(const MovieTvServer& server, const server_json::json& detail);
std::optional<MovieTvBookmark> fileBookmark(const server_json::json& row, const std::string& id);
}  // namespace jellyfin
