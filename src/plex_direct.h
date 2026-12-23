// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "movietv_stream.h"

namespace plex {

inline const char* location(const MovieTvOrigin& origin) {
  return origin.route == MovieTvRoute::Lan ? "lan" : "wan";
}

// Both delivery paths use the original for identity and external subtitles.
MovieTvResult<MovieTvFile> original(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvTitle& title, size_t version, size_t part);

bool downloadPath(const std::string& part, const std::string& path);
// Build the exact original descriptor. Only PlexClient::download may
// release it to a reader, after checking current account and library grants.
MovieTvResult<MovieTvFile> downloadFile(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const MovieTvTitle& title, const std::string& version, const Decodes& decodes);

std::optional<MovieTvError> direct(const MovieTvServer& server, const MovieTvOrigin& origin,
                                   const MovieTvFile& file,
                                   size_t version, size_t part, const std::string& partId,
                                   MovieTvBrowse::Cancel cancel);

}  // namespace plex
