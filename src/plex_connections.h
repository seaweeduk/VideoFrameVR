// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_json.h"

namespace plex {

bool identifier(const std::string& value);
bool validToken(const std::string& value);
std::string digest(const std::string& value);

MovieTvResult<MovieTvClient::Candidates> typedServer(const MovieTvLogin::Token& login, const std::string& device);
std::string viewerId(const std::string& accountToken, const server_json::json& viewer);
MovieTvClient::Candidates linkedServers(const server_json::json& resources, const std::string& device,
                                        const std::string& accountToken, const server_json::json& viewer);

using Attempts = std::vector<MovieTvOrigin>;
MovieTvResult<Attempts> attempts(const MovieTvServer& server);

// Ask every permitted address of a linked server who it is, all at once,
// without an account or device identifier. Prefers the LAN, then a direct
// remote route, and tries Plex Relay only if neither leads to the server.
// If only other devices answer, returns the first for the caller to report.
// Empty if nothing answers.
std::optional<MovieTvOrigin> nearest(const Attempts& origins, const std::string& machineId,
                                     MovieTvBrowse::Cancel cancel);

}  // namespace plex
