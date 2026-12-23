// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "oshash.h"
#include "server_http.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>

struct MovieTvFile {
  std::string serverId, item, version, fileName;  // opaque ids and the original basename
  server_http::Candidate at;  // verified address, credentials in its headers only
  std::string path;           // from "/", relative to at.base, no credentials
  std::string unverifiedHost = {};
  // On HTTP 401 from an active reader or a subtitle download. Signal
  // only this connection's owner, without blocking the other streams.
  std::function<void()> onRefused = {};
};

struct MovieTvSource;

// The same validator must cover both ends and the subsequent download.
struct MovieTvFingerprint {
  FileFingerprint print;
  std::string ifRange;  // strong ETag or HTTP date, not the header name
};
MovieTvResult<MovieTvFingerprint> movieTvFingerprint(const MovieTvFile& file, MovieTvBrowse::Cancel cancel);

// One original input shared by playback and previews. Last release stops
// even existing readers. An open never inherits an earlier binding.
class MovieTvStream {
 public:
  // Worker only. Checks byte ranges before publishing the locator.
  using Handle = std::shared_ptr<const MovieTvStream>;
  static MovieTvResult<Handle> open(MovieTvFile file, MovieTvBrowse::Cancel cancel,
                                    std::shared_ptr<std::atomic<uint64_t>> received = {});
  ~MovieTvStream();
  MovieTvStream(const MovieTvStream&) = delete;
  const std::string& locator() const { return locator_; }

 private:
  MovieTvStream() = default;
  std::string locator_;
  std::shared_ptr<MovieTvSource> source_;
};
