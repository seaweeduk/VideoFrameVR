// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "open_request.h"

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

// One account's association with a single original. Even when two copies
// share the video file, each has its own tracks, artwork and version key.
// No request references survive in the saved item or version.
struct MovieTvCopy {
  std::string server, service;
  MovieTvItem item;
  MovieTvVersion version;
  TitleTimeline timeline;
  std::string assets;  // generated directory name on the download's drive
  std::map<std::string, std::string> captions;  // external track id -> generated file name
  std::string poster;

  MovieTvPlay play() const;
  VideoKey key() const;
  std::string locator() const;
  std::string source() const;
  // Local paths, or empty if the asset wasn't saved. No disk access.
  std::string captionPath(const std::string& root, const std::string& track) const;
  std::string posterPath(const std::string& root) const;
};

// Watch state belongs to the account and title, across all its versions.
// All times in milliseconds; change times are UTC.
struct MovieTvBookmark {
  int64_t positionMs = 0;
  bool watched = false;
  std::optional<uint64_t> playCount;
  std::optional<int64_t> changedMs;
};

MovieTvBookmark movieTvBookmark(const MovieTvItem& item);

struct MovieTvEdit {
  int64_t positionMs = 0, durationMs = 0, changedMs = 0;
  bool finished = false;
  std::string version;  // an Offline watch must not sync to a replacement file
};

// Frozen by item ID while an edit is pending. Null means no group recorded.
// An empty map preserves rejected group evidence until a clean refresh.
using MovieTvSiblings = std::shared_ptr<const std::map<std::string, MovieTvBookmark>>;

struct MovieTvProgress {
  static constexpr std::size_t kMaxSiblings = 31;
  uint64_t revision = 0;
  MovieTvBookmark baseline;
  std::optional<MovieTvEdit> pending;
  MovieTvSiblings siblings = {};
};

// Offline's worker owns the files. The queue stores just the selected
// version and the generated names of assets it actually wrote.
struct MovieTvOriginal;
namespace movie_download {
std::shared_ptr<MovieTvCopy> describe(const MovieTvPlay& play, const std::string& service,
                                      const MovieTvTitle& title);
nlohmann::json save(const MovieTvCopy& copy);
std::shared_ptr<const MovieTvCopy> load(const nlohmann::json& row, bool done);
nlohmann::json save(const MovieTvProgress& progress);
std::optional<MovieTvProgress> progress(const nlohmann::json& row);
std::optional<MovieTvError> storeAssets(MovieTvCopy& copy, const std::string& root,
                                       const MovieTvOriginal& original, const MovieTvView::Connected& connection,
                                       MovieTvBrowse::Cancel cancel);
void removeAssets(const MovieTvCopy& copy, const std::string& root);
}  // namespace movie_download
