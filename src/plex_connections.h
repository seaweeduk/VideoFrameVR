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

// Only the anonymous identity request can try more than one of these.
using Attempts = std::vector<MovieTvOrigin>;
MovieTvResult<Attempts> attempts(const MovieTvServer& server);

}  // namespace plex
