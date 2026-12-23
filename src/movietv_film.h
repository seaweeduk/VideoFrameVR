// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "movietv_job.h"

// The open row stays put when a different cut has its own bookmark.
struct MovieTvFilm {
  MovieTvTitle title;
  std::string selected;
  bool choosing = false;
  bool more = false;

  using Check = MovieTvJob<MovieTvResult<MovieTvReview>>;
  double returnPosition = 0;
  std::variant<std::monostate, std::unique_ptr<Check>, MovieTvReview, MovieTvError> deletion;
  bool reviewing() const { return !std::holds_alternative<std::monostate>(deletion); }
  std::optional<MovieTvDeleteTarget> deleteTarget(const std::string& server) const;
  bool matches(const MovieTvDeleteReview& review) const;
  bool updateDelete();

  explicit MovieTvFilm(MovieTvTitle detail) : title(std::move(detail)) {
    if (const auto* initial = title.version({})) selected = initial->id;
  }

  const MovieTvVersion* version() const { return title.version(selected); }

  void choose(const std::string& id) {
    deletion = {};
    if (title.version(id)) selected = id;
    choosing = false;
  }
};
