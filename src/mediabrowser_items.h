// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "server_json.h"

struct MovieTvBookmark;

namespace mediabrowser {

constexpr int64_t kMaxFileSeconds = 365 * 86400;

// IDs and image tags are single opaque path components, never URLs.
bool key(const std::string& value);

// Parse one card or detail without fetching its media sources or siblings.
MovieTvResult<MovieTvItem> item(const server_json::json& detail, bool allowed);

// An exact-ID row used to reconcile progress must not default missing fields to zero.
std::optional<MovieTvBookmark> fileBookmark(const server_json::json& row, const std::string& id);

void credit(MovieTvItem& item, const server_json::json& person);

}  // namespace mediabrowser
