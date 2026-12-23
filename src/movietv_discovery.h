// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"
#include "movietv_job.h"

// One independent search per instance. Use a registered client, which
// outlives the worker. Destroying the search cancels it and drops late replies.
class MovieTvDiscovery {
 public:
  using Result = MovieTvResult<std::vector<MovieTvClient::Found>>;
  const std::string service;

  explicit MovieTvDiscovery(const MovieTvClient& client)
      : service(client.service().id), job_([&client](const auto& cancel) { return client.discover(cancel); }) {}

  bool take(Result& result) { return job_.take(result); }

 private:
  MovieTvJob<Result> job_;
};
