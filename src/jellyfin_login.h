#pragma once

#include "jellyfin_request.h"

namespace jellyfin {

bool identifier(const std::string& id);
std::string serverName(const server_json::json& data, const char* field);
std::optional<MovieTvOrigin> directOrigin(const MovieTvServer& server);

// Never attach a saved token, even during a reconnect.
MovieTvResult<server_json::json> anonymous(const MovieTvServer& server, const std::string& path,
                                           MovieTvBrowse::Cancel cancel, Method method = Method::Get,
                                           const server_json::json& body = nullptr);
MovieTvResult<server_json::json> pollApproval(const MovieTvServer& server, const std::string& secret,
                                              MovieTvBrowse::Cancel cancel);
std::optional<MovieTvError> identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel);

}  // namespace jellyfin
