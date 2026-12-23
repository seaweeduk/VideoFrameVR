#pragma once

#include "movietv.h"
#include "movietv_job.h"

// One entry in the navigation stack. Progress belongs to the title, even
// when the viewer chooses a different file.
struct MovieTvFilm {
  MovieTvTitle title;
  size_t selected = 0;
  bool choosing = false;
  bool more = false;

  using Check = MovieTvJob<MovieTvResult<MovieTvReview>>;
  double returnPosition = 0;
  std::variant<std::monostate, std::unique_ptr<Check>, MovieTvReview, MovieTvError> deletion;
  bool reviewing() const { return !std::holds_alternative<std::monostate>(deletion); }
  std::optional<MovieTvDeleteTarget> deleteTarget(const std::string& server) const;
  bool matches(const MovieTvDeleteReview& review) const;
  bool updateDelete();

  const MovieTvVersion* version() const {
    return selected < title.versions.size() ? &title.versions[selected] : nullptr;
  }

  void choose(size_t index) {
    deletion = {};
    if (index < title.versions.size()) selected = index;
    choosing = false;
  }
};
