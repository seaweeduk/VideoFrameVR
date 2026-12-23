// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_request.h"

namespace emby {

using mediabrowser::encode;
using mediabrowser::Method;
extern const mediabrowser::Http request;

inline auto authorizedOrigin(const MovieTvServer& server, const MovieTvOrigin& origin) {
  return request.authorizedOrigin(server, origin);
}
inline auto previewBytes(const MovieTvServer& server, const MovieTvOrigin& origin,
                         const std::string& path, MovieTvBrowse::Cancel cancel, long timeoutMs) {
  return request.previewBytes(server, origin, path, cancel, timeoutMs);
}

}  // namespace emby
