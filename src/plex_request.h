// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_http.h"
#include "server_json.h"

namespace plex {

// Bind the server grant to the exact route and optional IP verified by connect.
std::optional<server_http::Candidate> authorizedOrigin(
    const MovieTvServer& server, const MovieTvOrigin& origin,
    const std::string& platform, const std::string& accept);

// Authenticated GET on the origin selected by connect. Returns the JSON
// document, including its MediaContainer. Callers supply only relative paths.
MovieTvResult<server_json::json> request(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const std::string& path, MovieTvBrowse::Cancel cancel,
                                         const std::string& platform = "Linux",
                                         const std::vector<std::string>& headers = {});

MovieTvResult<server_json::json> metadata(const MovieTvServer& server, const MovieTvOrigin& origin,
                                          const std::string& key, MovieTvBrowse::Cancel cancel);

// The account gate covers this write and the following decision and start.
// Null leaves the account's current choice.
std::optional<MovieTvError> selectTracks(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const std::string& part, const MovieTvTrack* audio,
                                         const MovieTvTrack* subtitle, MovieTvBrowse::Cancel cancel);

MovieTvResult<std::string> master(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const std::string& path, const std::vector<std::string>& headers,
                                  MovieTvBrowse::Cancel cancel);
void stop(const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& session,
          bool uncertain, MovieTvBrowse::Cancel stopping);

}  // namespace plex
