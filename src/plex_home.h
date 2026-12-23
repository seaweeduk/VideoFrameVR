// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "server_json.h"

#include <string_view>

namespace plex {

bool validId(std::string_view value);
std::string id(const server_json::json& row, const char* key);
std::optional<MovieTvItem> card(const server_json::json& row, const MovieTvHome& home,
                               const std::string& section = {});
bool picturePath(std::string_view ref);
MovieTvHome home(const server_json::json& sections, const server_json::json& hubs);
std::vector<std::string> downloadSections(const server_json::json& sections, const server_json::json& providers,
                                          bool shared);
bool permitsDownload(const server_json::json& row);

}  // namespace plex
