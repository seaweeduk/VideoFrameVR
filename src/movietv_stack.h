// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_film.h"
#include "movietv_filters.h"
#include "movietv_list.h"
#include "movietv_show.h"

// Only the top screen makes requests. A screen under it keeps its rows,
// including a random order, until a navigation row starts a new visit.
class MovieTvStack {
 public:
  struct Home {
    double scroll = 0;
    bool forward = true;
    std::vector<size_t> pages;
  };
  struct Grid {
    MovieTvList list;
    double scroll = 0;
    bool forward = true;
    MovieTvFilters filters;
    std::optional<int> landed;
    bool folders = false;
  };
  struct Search {
    using Job = MovieTvJob<MovieTvResult<std::vector<MovieTvShelf>>>;
    struct Empty {};
    struct Waiting {};
    std::string typed, sent;
    Home paging;
    std::variant<Empty, Waiting, std::unique_ptr<Job>, MovieTvHome, MovieTvError> results;
    void submit();
    bool update(const MovieTvBrowse& browse);
    void refresh(const MovieTvUpdate& update);
  };
  struct Detail {
    MovieTvItem initial;
    using Job = MovieTvJob<MovieTvResult<MovieTvTitle>>;
    struct Waiting {};
    std::variant<Waiting, std::unique_ptr<Job>, MovieTvError> load;
  };
  struct ExpandedTags {
    std::optional<double> episodePosition;  // when the header switches to scrolling with the episodes
  };
  using Screen = std::variant<Home, Grid, Search, Detail, MovieTvFilm, MovieTvShow>;
  struct Entry {
    std::string name;
    Screen screen;
    double position = 0;
    std::string selected;
    std::optional<MovieTvPlaylistEntry> playlist;
    std::optional<ExpandedTags> tags;
  };

  MovieTvStack();
  void start(std::string name, MovieTvBrowse browse);
  void open(const MovieTvLibrary& library, const std::string& sort, bool descending);
  void open(const MovieTvItem& item);
  void open(std::string name, MovieTvQuery query);
  void credits(std::string name, const std::vector<MovieTvItem>& people);
  void search(std::string name);
  void back(size_t level);
  void leave(double position);
  void retry();
  void refresh(const MovieTvUpdate& update);
  void invalidate(const MovieTvDeleteTarget& target);
  void review(const MovieTvDeleteTarget& target, double position);
  bool update();

  Entry& top() { return path_.back(); }
  const std::vector<Entry>& path() const { return path_; }
  const std::string& library() const;

 private:
  std::vector<Entry> path_;
  MovieTvBrowse browse_;
  void fetch(Detail& detail);
};
