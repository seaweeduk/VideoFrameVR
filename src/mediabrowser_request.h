// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_http.h"
#include "server_json.h"

namespace mediabrowser {

enum class Method { Get, Post, Delete, Title };  // Title: GET the selected item, which may have disappeared

// Escape one path segment or query value, not a complete route.
std::string encode(const std::string& value);

bool identifier(const std::string& id);
std::string serverName(const server_json::json& data, const char* field);
std::optional<MovieTvOrigin> directOrigin(const MovieTvServer& server);

// Each service supplies its own header format. Setup requests always
// pass an empty token and user ID, even when checking a saved address.
struct Http {
  using Cancel = MovieTvBrowse::Cancel;
  using Json = server_json::json;
  std::vector<std::string> (*headers)(const MovieTvCredentials&);

  std::optional<server_http::Candidate> authorizedOrigin(const MovieTvServer&, const MovieTvOrigin&) const;
  MovieTvResult<Json> anonymous(const MovieTvServer&, const std::string& path, Cancel,
                                Method method = Method::Get, const Json& body = nullptr) const;
  MovieTvResult<Json> pollApproval(const MovieTvServer&, const std::string& secret, Cancel) const;

  // Paths start with "/" relative to the checked base. No body is
  // distinct from an empty object. A 204 returns JSON null.
  MovieTvResult<Json> operator()(const MovieTvServer&, const MovieTvOrigin&, const std::string& path,
                                 Cancel, Method method = Method::Get, const std::optional<Json>& body = {}) const;
  MovieTvResult<Json> operator()(const MovieTvServer&, const MovieTvOrigin&, const std::string& path,
                                 Cancel, Method method, const Json& body) const;
  // Strict viewer reads and one bodyless DELETE. On 401 only the
  // provider's viewer route can establish that the login expired.
  MovieTvResult<Json> deletionRequest(const MovieTvServer&, const MovieTvOrigin&, const std::string& viewer,
                                      const std::string& path, Cancel, Method method = Method::Get) const;
  MovieTvResult<std::string> pictureBytes(CURL*, const MovieTvServer&, const MovieTvOrigin&,
                                          const std::string& path, Cancel) const;
  MovieTvResult<std::string> previewBytes(const MovieTvServer&, const MovieTvOrigin&,
                                          const std::string& path, Cancel, long timeoutMs) const;
};

std::string deviceFields(const std::string& device);

}  // namespace mediabrowser
