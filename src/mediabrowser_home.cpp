// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"
#include "mediabrowser_items.h"
#include "strings.h"

#include <algorithm>

namespace mediabrowser {
namespace {

using Layout = MovieTvShelf::Layout;
using Library = MovieTvLibrary::Type;
using Type = MovieTvItem::Type;
using Reason = MovieTvError::Reason;
using server_json::json;
using server_json::text;
constexpr size_t kShelfSize = 24;

std::optional<Library> libraryType(const json& row, bool folderViews) {
  const auto kind = text(row, "CollectionType");
  if (kind == "movies") return Library::Movies;
  if (kind == "tvshows") return Library::Shows;
  if (kind == "homevideos") return Library::Videos;
  if (!folderViews) return {};
  if (kind == "folders") return Library::Folders;
  // Mixed libraries have a null collection type, usually omitted on the wire.
  const auto type = row.find("CollectionType");
  if (text(row, "Type") == "CollectionFolder" && (type == row.end() || type->is_null())) return Library::Mixed;
  return {};
}

bool accepts(Layout layout, Type type) {
  if (layout == Layout::NextUp) return type == Type::Episode;
  if (layout == Layout::Continue) return type == Type::Movie || type == Type::Video || type == Type::Episode;
  if (layout == Layout::RecentMovies) return type == Type::Movie;
  return type == Type::Show || type == Type::Season || type == Type::Episode;
}

// Latest is an array per library. Keep each reply in server order,
// including grouped seasons and individual episodes on the same shelf.
std::optional<MovieTvError> fill(const Api& api, const MovieTvServer& server, const MovieTvOrigin& origin,
                                 const std::string& path, MovieTvShelf& shelf, MovieTvBrowse::Cancel cancel,
                                 size_t remaining = 1) {
  if (shelf.items.size() == kShelfSize) return {};
  const auto wanted = std::max<size_t>(1, (kShelfSize - shelf.items.size()) / remaining);
  auto result = api.request(server, origin, path + "&Limit=" + std::to_string(wanted), cancel);
  if (auto* error = std::get_if<MovieTvError>(&result)) return *error;
  const auto& data = std::get<json>(result);
  const auto* rows = &data;
  if (shelf.layout == Layout::Continue || shelf.layout == Layout::NextUp) {
    const auto it = data.find("Items");
    if (it == data.end()) return MovieTvError{Reason::InvalidReply};
    rows = &*it;
  }
  if (!rows->is_array() || rows->size() > wanted) return MovieTvError{Reason::InvalidReply};
  for (const auto& row : *rows) {
    auto result = api.item(row);
    if (auto* card = std::get_if<MovieTvItem>(&result); card && accepts(shelf.layout, card->type))
      shelf.items.push_back(std::move(*card));
  }
  return {};
}

}  // namespace

MovieTvResult<MovieTvHome> Client::home(const MovieTvServer& server, const MovieTvOrigin& origin, Cancel cancel) const {
  if (!key(server.credentials.userId)) return MovieTvError{Reason::InvalidAddress};
  const auto paths = api.paths(server.credentials.userId);
  auto result = api.request(server, origin, paths.views, cancel);
  if (auto* error = std::get_if<MovieTvError>(&result)) return *error;
  const auto& data = std::get<json>(result);
  const auto rows = data.find("Items");
  if (rows == data.end() || !rows->is_array()) return MovieTvError{Reason::InvalidReply};
  MovieTvHome home;
  for (const auto& row : *rows) {
    const auto type = libraryType(row, api.folderViews);
    if (!type) continue;
    auto id = text(row, "Id");
    auto name = text(row, "Name");
    if (!key(id) || name.empty()) return MovieTvError{Reason::InvalidReply};
    home.libraries.push_back({*type, std::move(id), std::move(name)});
  }
  MovieTvShelf resume{Layout::Continue, "Resume", {}, {}, &MovieTvStrings::continueWatching};
  MovieTvShelf next{Layout::NextUp, "NextUp", {}, {}, &MovieTvStrings::nextUp};
  MovieTvShelf movies{Layout::RecentMovies, "Movie", {}, {}, &MovieTvStrings::recentMovies};
  MovieTvShelf shows{Layout::RecentShows, "Episode", {}, {}, &MovieTvStrings::recentShows};
  // UserViews is enough to browse. Keep earlier shelves if the connection
  // drops, without waiting for another timeout for each remaining library.
  bool reachable = true;
  auto load = [&](const std::string& path, MovieTvShelf& shelf, size_t remaining = 1) -> std::optional<MovieTvError> {
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (!reachable) return {};
    auto error = fill(api, server, origin, path, shelf, cancel, remaining);
    if (!error || error->reason == Reason::InvalidReply) return {};
    if (error->reason != Reason::Unreachable || cancel) return error;
    reachable = false;
    return {};
  };
  if (auto error = load(paths.resume, resume)) return *error;
  if (auto error = load(paths.nextUp, next)) return *error;
  const auto latest = "/Users/" + server.credentials.userId + "/Items/Latest?GroupItems=true&ParentId=";
  for (const auto type : {Library::Movies, Library::Shows}) {
    auto& shelf = type == Library::Movies ? movies : shows;
    size_t remaining = std::count_if(home.libraries.begin(), home.libraries.end(),
                                     [type](const auto& lib) { return lib.type == type; });
    for (const auto& library : home.libraries) {
      if (library.type != type) continue;
      const auto path = latest + library.id + "&IncludeItemTypes=" + shelf.id;
      if (auto error = load(path, shelf, remaining--)) return *error;
    }
  }
  if (cancel) return MovieTvError{Reason::Unreachable};
  for (auto* shelf : {&resume, &next, &movies, &shows})
    if (!shelf->items.empty()) home.shelves.push_back(std::move(*shelf));
  return home;
}

}  // namespace mediabrowser
