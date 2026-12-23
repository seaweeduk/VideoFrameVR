// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_list.h"

#include <set>

// The season strip has its own page. Turning it doesn't change the episodes
// below it until a season is chosen.
class MovieTvShow {
 public:
  MovieTvShow(MovieTvTitle title, MovieTvBrowse browse, MovieTvItem initial);

  MovieTvTitle title;
  bool update();
  void cancel();
  void retry();
  void refresh(const MovieTvUpdate& update);

  const MovieTvList& seasons() const { return seasons_; }
  const MovieTvList& episodes() const { return episodes_; }
  std::optional<int> selected() const { return selected_; }
  int seasonStart() const { return seasonStart_; }
  void wantSeasons(int capacity);
  void turnSeasons(int direction);
  void selectSeason(int index);

  const MovieTvItem* next() const;
  bool locating() const { return stage_ != Stage::Browsing; }
  std::optional<int> takeFocus();  // once, when the opening episode is found
  void wantEpisodes(int first, int count);

  bool summaryOpen = false;
  const std::set<int>& expanded() const { return expanded_; }
  void toggleEpisode(int index);

 private:
  enum class Stage { FindSeason, FindEpisode, Browsing };
  void locate();
  void locateEpisode();
  void openSeason(int index);
  void focus(int index);

  MovieTvList seasons_, episodes_;
  MovieTvItem target_;
  Stage stage_ = Stage::FindSeason;
  int cursor_ = 0;
  std::optional<int> selected_, focus_, probe_;
  int fallback_ = 0;
  int capacity_ = 1, seasonStart_ = 0, firstEpisode_ = 0;
  bool forward_ = true;
  std::set<int> expanded_;
};
