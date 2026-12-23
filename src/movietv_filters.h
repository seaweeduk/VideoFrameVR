// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "movietv_job.h"

class MovieTvList;

// One library visit. The query owns the selections. The picker keeps the
// choices it has fetched, including the names of selections in other rows.
class MovieTvFilters {
 public:
  using Choices = std::vector<MovieTvChoice>;

  const MovieTvFilter* current(const MovieTvList& list) const;
  const Choices& choices(const MovieTvFilter& filter) const;
  const Choices& visible(const MovieTvFilter& filter) const {
    return search_.empty() ? choices(filter) : matches_;
  }
  const std::string& search() const { return search_; }
  void search(const MovieTvFilter& filter, const std::string& text, const MovieTvStrings& labels);
  void open(const MovieTvList& list);
  void close();
  bool update();
  bool loading() const { return std::holds_alternative<std::unique_ptr<Job>>(state_); }
  const MovieTvError* error() const { return std::get_if<MovieTvError>(&state_); }

  // Press a row (also retries a failed request), or one of its choices.
  // True when the posters must start again at the first result.
  bool press(MovieTvList& list, const std::string& id, std::optional<std::string> value = {});
  void clear(MovieTvList& list);

  double filterRow = 0, choiceRow = 0;

 private:
  using Job = MovieTvJob<MovieTvResult<Choices>>;
  struct Closed {};
  struct Ready {};
  std::variant<Closed, Ready, std::unique_ptr<Job>, MovieTvError> state_;
  std::string current_;
  std::string search_;
  Choices matches_;
  std::map<std::string, Choices> fetched_;

  void show(const MovieTvList& list, const MovieTvFilter& filter);
};
