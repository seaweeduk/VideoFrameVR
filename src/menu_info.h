// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_parts.h"
#include "menu_style.h"

#include <cctype>

namespace {
namespace info {
constexpr double kCoverH = kCoverWidth * 9 / 16;
constexpr double kDetailsW = kRight - kRightX;
constexpr double kBodyY = kPagePad + 96 + kit::kSpace;
constexpr double kFooterY = kBrowserHeight - kPagePad - kit::kRowStep;

inline std::string upper(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}
}  // namespace info
}  // namespace

struct InfoMenu {
  enum class Page { Overview, Details };
  Page page = Page::Overview;
  bool expanded = false;
  size_t castStart = 0;
  float rating = 0;
  std::optional<uint64_t> plays;

  // The cover is drawn after layout. Scrolling isn't evidence of a Stash match.
  enum class Cover { File, Scene, Source };
  Cover cover = Cover::File;
};

struct PlayingDetails {
  std::string resolution, fps, picture, projection, videoRate, decoder;
  std::string audio, audioName, audioRate, spatial, subtitles;
  Lamp spatialLamp = Lamp::None;
  PlayingDetails(const MenuView& v, const Strings& t);
};

struct Menu::Impl::InfoLayout {
  struct Overview;
  Impl& m;
  const MenuView& v;
  const Strings& t;
  InfoMenu& state;
  const PlayingDetails data{v, t};

  double history();
  static void facts(Impl& m, double y, Icon icon, const char* title,
                    std::initializer_list<std::pair<const char*, std::string>> rows);
  void summary(double y, Icon icon, const char* title, const std::string& main, const std::string& detail);
  double summaries(double y);
  void file(double y, bool scene);
  void tracks(double y, const MovieTvVersion* original = nullptr);
  double comparison(double y, const MovieTvVersion& original);
  void movie(const MovieTvAbout& about);
  static void drawMovie(Impl& m, cairo_t* cr, const MovieTvAbout& about);
  double movieHistory(const MovieTvAbout& about, bool connected);
  void overview(const MovieTvTitle& title, bool connected);
};
