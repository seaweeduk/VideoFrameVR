// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "library.h"
#include "movietv.h"
#include "open_request.h"

#include <memory>

struct Decodes;
struct MenuCommand;
struct MenuView;
class Offline;
struct StreamSetting;

// The frame loop owns one registry. Each enabled server connects on its
// own; a slow server cannot delay another server or the sign-in screen.
class MovieTvServers {
 public:
  MovieTvServers(const Decodes& decodes, Offline& offline, Library::KeyedTracks tracks);
  ~MovieTvServers();
  void update();
  bool opening() const;
  void shutdown();
  std::shared_ptr<const StreamPreferences> preferences(const std::string& id) const;
  SkipMode skipMode(const std::string& server, TitleSegment::Kind kind) const;
  void noteMarkers(const StreamOpen& stream);
  void set(const StreamSetting& setting);
  std::optional<MovieTvError> takeError();
  std::optional<MovieTvResult<OpenRequest>> takeOpen(bool blocked);
  bool handle(const MenuCommand& command);
  void fill(MenuView& view) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
