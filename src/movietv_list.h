// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "movietv_job.h"

#include <map>

// One query on the navigation stack. Indices are server positions, never
// season numbers or item ids. Random order can repeat an id on another page.
class MovieTvList {
 public:
  MovieTvList(MovieTvBrowse browse, MovieTvQuery query);
  explicit MovieTvList(const std::vector<MovieTvItem>& credits);

  const MovieTvItem* at(int index) const;  // null until loaded or out of range
  int total() const { return total_.value_or(0); }
  bool known() const { return total_.has_value(); }
  const MovieTvQuery& query() const { return query_; }
  const std::vector<MovieTvSort>& sorts() const { return sorts_; }
  const std::vector<MovieTvFilter>& filters() const { return filters_; }
  const MovieTvBrowse& browse() const { return browse_; }
  const std::vector<MovieTvLetter>& letters() const { return letters_; }
  std::optional<int> unfiltered() const { return unfiltered_; }

  void reset(MovieTvQuery query);  // fresh pages even for the same query
  void want(int first, int count, bool forward);
  bool update();  // poll on each frame, true when the list changed
  void cancel();  // keep loaded pages for Back, resume with want()
  void retry();
  void refresh(const MovieTvItem& item);
  const MovieTvError* error() const;

 private:
  using Job = MovieTvJob<MovieTvResult<MovieTvPage>>;
  struct Idle {};
  struct Pending { int offset; };
  struct Loading {
    int offset, limit;
    std::unique_ptr<Job> job;
  };
  struct Failed { int offset; MovieTvError error; };

  std::optional<int> missing(int first, int end) const;
  void schedule();
  void start(int offset);
  void store(MovieTvPage page);
  void requestLetters();
  bool takeLetters();

  MovieTvBrowse browse_;
  MovieTvQuery query_;
  std::optional<int> total_;
  std::vector<MovieTvSort> sorts_;
  std::vector<MovieTvFilter> filters_;
  std::optional<int> unfiltered_;
  using IndexJob = MovieTvJob<MovieTvResult<std::vector<MovieTvLetter>>>;
  struct Needed {};
  struct Done {};
  std::variant<Needed, std::unique_ptr<IndexJob>, Done> index_;
  std::weak_ptr<const MovieTvQuery> indexWorker_;
  std::vector<MovieTvLetter> letters_;
  std::map<int, std::vector<MovieTvItem>> pages_;
  int first_ = 0, count_ = 0;
  bool forward_ = true;
  std::variant<Idle, Pending, Loading, Failed> state_;
  std::weak_ptr<const MovieTvQuery> workers_[2];
};
