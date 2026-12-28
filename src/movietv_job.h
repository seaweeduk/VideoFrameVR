// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "async.h"
#include "server_http.h"

#include <atomic>
#include <memory>
#include <utility>

// A request and its mailbox travel together. Replacing a job cancels its
// network call and drops any late reply, even if the next request has the
// same parameters. Workers never hold a reference to their caller.
template <typename Reply>
class MovieTvJob {
 public:
  template <typename Work>
  explicit MovieTvJob(Work work) {
    answer_.start([cancel = cancel_, work = std::move(work)]() mutable {
      const server_http::JobConnections connections;
      return work(*cancel);
    });
  }
  MovieTvJob(const MovieTvJob&) = delete;
  MovieTvJob& operator=(const MovieTvJob&) = delete;
  ~MovieTvJob() { *cancel_ = true; }

  bool take(Reply& reply) { return answer_.take(reply); }

 private:
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  Async<Reply> answer_;
};
