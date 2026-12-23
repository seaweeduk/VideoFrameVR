#pragma once

#include "movietv_client.h"
#include "server_http.h"
#include "server_json.h"

namespace jellyfin {

enum class Method { Get, Post, Delete, Title };  // Title: GET the selected item, which may have disappeared

// Escape one path segment or query value, not a complete route.
std::string encode(const std::string& value);

// For original and subtitle readers. Keep the checked base, including
// its sub-path, and pass the server's certificate choice to the reader.
std::optional<server_http::Candidate> authorizedOrigin(const MovieTvServer& server, const MovieTvOrigin& origin);

// Authenticated paths start with "/" relative to the checked base.
// No body is distinct from an empty object. A 204 returns JSON null.
MovieTvResult<server_json::json> request(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const std::string& path, MovieTvBrowse::Cancel cancel,
                                         Method method = Method::Get,
                                         const std::optional<server_json::json>& body = {});
MovieTvResult<server_json::json> request(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const std::string& path, MovieTvBrowse::Cancel cancel,
                                         Method method, const server_json::json& body);
// No redirects, including the review reads. Only a 204 acknowledges a deletion.
MovieTvResult<server_json::json> deletionRequest(const MovieTvServer&, const MovieTvOrigin&,
                                                 const std::string& path, MovieTvBrowse::Cancel,
                                                 Method method = Method::Get);
MovieTvResult<std::string> pictureBytes(CURL* worker, const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const std::string& path, MovieTvBrowse::Cancel cancel);

// Optional markers and seek sheets. A missing resource returns empty bytes.
MovieTvResult<std::string> previewBytes(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const std::string& path, MovieTvBrowse::Cancel cancel, long timeoutMs);

}  // namespace jellyfin
