// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "server_json.h"

namespace plex {

bool deleteTarget(const MovieTvServer&, const MovieTvOrigin&, const MovieTvDeleteTarget&);
bool canDelete(const MovieTvHome&, const MovieTvItem&, const server_json::json& detail);
MovieTvResult<MovieTvDeletePlan> deletePlan(const MovieTvHome&, const MovieTvDeleteTarget&,
                                            const server_json::json& sections, const server_json::json& detail);
bool singleEpisode(const MovieTvDeletePlan&, const server_json::json& children);

}  // namespace plex
