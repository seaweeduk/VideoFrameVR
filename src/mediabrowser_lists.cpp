// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"
#include "mediabrowser_items.h"
#include "strings.h"

namespace mediabrowser {

std::string listPath(const Api& api, const Paths& paths, const MovieTvHome& home, const MovieTvQuery& query) {
  using Source = MovieTvQuery::Source;
  if (!query.filters.empty() || !query.sort.empty()) return {};
  const auto recursive = paths.items + "?Recursive=true&IncludeItemTypes=";
  if (query.source == Source::Playlists && query.id.empty())
    return recursive + "Playlist&SortBy=SortName" + (api.videoPlaylists ? "&MediaTypes=Video" : "");
  if (query.source == Source::Tag) {
    if ((query.tagKind != "Genres" && query.tagKind != "Tags") || query.id.find('|') != query.id.npos) return {};
    const auto value = encode(query.id);
    if (value.empty()) return {};
    const char* types = query.includeEpisodes ? "Movie,Series,Episode&Fields=PlayAccess" : "Movie,Series";
    return recursive + types + "&SortBy=SortName&" + query.tagKind + "=" + value;
  }
  if (!key(query.id)) return {};
  if (query.source == Source::Person) {
    const char* types = query.includeEpisodes ? "Movie,Series,Episode&Fields=People,PlayAccess" : "Movie,Series&Fields=People";
    return recursive + types + "&SortBy=SortName&PersonIds=" + query.id;
  }
  if (query.source == Source::Playlist) return "/Playlists/" + query.id + "/Items" + paths.playlistItems;
  if (query.source == Source::Collections && library(home, query.id))
    return recursive + "BoxSet&SortBy=SortName&ParentId=" + query.id;
  const auto children = paths.items + "?Recursive=false&ParentId=" + query.id;
  if (query.source == Source::Collection) return children + "&IncludeItemTypes=Movie,Series,Video,Episode";
  if (query.source == Source::Folder)
    return children + "&IncludeItemTypes=Folder,Movie,Series,Episode,Season,Video"
                      "&SortBy=SortName" + api.groupOverride;
  if (query.source == Source::Seasons)
    return children + api.seasonFilter + "&SortBy=SortName&SortOrder=Ascending&IncludeItemTypes=Season&Fields=ChildCount";
  // The season already orders specials by air date. Sorting again moves them
  // to the front. Its in-memory filter needs an explicit virtual exclusion.
  if (query.source == Source::Episodes)
    return children + api.episodeFilter + "&IncludeItemTypes=Episode&Fields=Overview";
  return {};
}

MovieTvResult<std::vector<MovieTvShelf>> Client::search(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome&,
    const std::string& text, int limit, Cancel cancel) const {
  using Type = MovieTvItem::Type;
  using Layout = MovieTvShelf::Layout;
  using Reason = MovieTvError::Reason;
  const auto term = encode(text);
  if (term.empty() || limit < 1) return MovieTvError{Reason::InvalidAddress};
  struct Group {
    Type type;
    MovieTvShelf shelf;
  };
  Group groups[] = {
      {Type::Movie, {Layout::Posters, "Movie", {}, {}, &MovieTvStrings::movies}},
      {Type::Show, {Layout::Posters, "Series", {}, {}, &MovieTvStrings::shows}},
      {Type::Episode, {Layout::Wide, "Episode", {}, {}, &MovieTvStrings::episodes}},
      {Type::Video, {Layout::Posters, "Video", {}, {}, &MovieTvStrings::videos}},
      {Type::Collection, {Layout::Posters, "BoxSet", {}, {}, &MovieTvStrings::collections}},
      {Type::Person, {Layout::Posters, "Person", {}, {}, &MovieTvStrings::people}}};
  const auto params = "SearchTerm=" + term + "&StartIndex=0&Limit=" + std::to_string(limit);
  const auto paths = api.paths(server.credentials.userId);
  const auto items = paths.items + "?Recursive=true&IncludeItemTypes=Movie,Series,Episode,Video,BoxSet&";
  for (const auto& path : {items, paths.people}) {
    auto reply = api.request(server, origin, path + params, cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& data = std::get<server_json::json>(reply);
    // Person search can report a zero total even with matching rows.
    // This shelf is a single bounded result, never a paged list.
    const auto rows = data.find("Items");
    if (rows == data.end() || !rows->is_array() || rows->size() > size_t(limit))
      return MovieTvError{Reason::InvalidReply};
    if (path != paths.people && !window(api, data, 0, limit)) return MovieTvError{Reason::InvalidReply};
    for (const auto& row : *rows) {
      auto parsed = api.item(row);
      if (auto* card = std::get_if<MovieTvItem>(&parsed)) {
        for (auto& group : groups) {
          if (group.type != card->type) continue;
          group.shelf.items.push_back(std::move(*card));
          break;
        }
      }
    }
  }
  std::vector<MovieTvShelf> result;
  for (auto& group : groups)
    if (!group.shelf.items.empty()) result.push_back(std::move(group.shelf));
  return result;
}

}  // namespace mediabrowser
