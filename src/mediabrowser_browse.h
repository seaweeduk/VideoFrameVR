// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_client.h"
#include "mediabrowser_request.h"

namespace mediabrowser {

// User-scoped routes. A query prefix ends with '?' or '&'.
struct Paths {
  std::string views, resume, nextUp, nextEpisode, items, people, playlistItems;
  std::string watched, favorite;
};

struct Filters {
  bool groupedLists = false;
  bool seriesFiles = false;
  bool extendedOrder = false;  // beyond title, date added and shuffle for shows and personal videos
  bool streamTypes = false;
  bool collections = false;
  bool resolutionSort = false;
  const char* hd = "&IsHd=true";
  const char* sd = "&IsHd=false";
};

struct Api {
  using Cancel = MovieTvBrowse::Cancel;
  using Json = server_json::json;
  const Http& request;
  const char* discovery;
  const char* suffix;
  std::optional<MovieTvError> (*identify)(MovieTvServer&, Cancel);
  Paths (*paths)(const std::string& user);
  MovieTvResult<MovieTvItem> (*item)(const Json&);
  std::optional<MovieTvError> (*media)(const MovieTvServer&, const MovieTvOrigin&, const Json&, MovieTvTitle&, Cancel);
  const char* groupOverride;
  const char* fields = "SortName";
  const char* seasonFilter = "";
  const char* episodeFilter = "";
  bool echoesOffset = false;
  bool echoesItem = false;
  bool videoPlaylists = false;
  bool folderViews = false;
  Filters filters = {};
  MovieTvResult<Json> (*quickConnect)(MovieTvServer&, const MovieTvClient::ShowCode&, Cancel) = nullptr;
  std::optional<MovieTvError> (*episodeState)(const MovieTvServer&, const MovieTvOrigin&, Json&, Cancel) = nullptr;
  bool (*canDelete)(const MovieTvServer&, const Json&) = nullptr;
};

std::optional<MovieTvError> identify(const Http& request, MovieTvServer& server, MovieTvBrowse::Cancel cancel,
                                      const char* minimum, bool (*accepts)(const server_json::json&));
MovieTvService service(std::string id, std::string name);

const MovieTvLibrary* library(const MovieTvHome& home, const std::string& id);

// Build the library query and its controls from the same supported options.
MovieTvResult<std::string> libraryPath(const Api& api, const Paths& paths, MovieTvLibrary::Type type,
                                       const MovieTvQuery& query, MovieTvPage& page);
std::string listPath(const Api& api, const Paths& paths, const MovieTvHome& home, const MovieTvQuery& query);

// A short window is valid if it advances and preserves absolute offsets.
std::optional<int> window(const Api& api, const server_json::json& data, int offset, int limit);

}  // namespace mediabrowser
