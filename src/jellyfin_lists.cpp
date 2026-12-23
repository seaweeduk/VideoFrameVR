#include "jellyfin_browse.h"

#include "jellyfin_client.h"
#include "jellyfin_items.h"
#include "jellyfin_request.h"
#include "strings.h"

namespace jellyfin {

std::string listPath(const MovieTvHome& home, const MovieTvQuery& query) {
  using Source = MovieTvQuery::Source;
  if (!query.filters.empty() || !query.sort.empty()) return {};
  if (query.source == Source::Playlists && query.id.empty())
    return "/Items?Recursive=true&IncludeItemTypes=Playlist&MediaTypes=Video&SortBy=SortName";
  if (query.source == Source::Tag) {
    if ((query.tagKind != "Genres" && query.tagKind != "Tags") || query.id.find('|') != query.id.npos) return {};
    const auto value = encode(query.id);
    if (value.empty()) return {};
    return "/Items?Recursive=true&IncludeItemTypes=Movie,Series&SortBy=SortName&" + query.tagKind + "=" + value;
  }
  if (!key(query.id)) return {};
  if (query.source == Source::Person)
    return "/Items?Recursive=true&IncludeItemTypes=Movie,Series&Fields=People&SortBy=SortName&PersonIds=" + query.id;
  if (query.source == Source::Playlist) return "/Playlists/" + query.id + "/Items?Fields=SortName";
  if (query.source == Source::Collections && library(home, query.id))
    return "/Items?Recursive=true&IncludeItemTypes=BoxSet&SortBy=SortName&ParentId=" + query.id;
  const auto children = "/Items?Recursive=false&ParentId=" + query.id;
  if (query.source == Source::Collection) return children + "&IncludeItemTypes=Movie,Series,Video,Episode";
  if (query.source == Source::Folder)
    return children + "&IncludeItemTypes=Folder,Movie,Series,Episode,Season,Video"
                      "&SortBy=SortName&CollapseBoxSetItems=false";
  if (query.source == Source::Seasons)
    return children + "&IsMissing=false&SortBy=SortName&SortOrder=Ascending&IncludeItemTypes=Season&Fields=ChildCount";
  // The season already orders specials by air date. Sorting again moves them
  // to the front. Its in-memory filter needs an explicit virtual exclusion.
  if (query.source == Source::Episodes)
    return children + "&IsMissing=false&ExcludeLocationTypes=Virtual&IncludeItemTypes=Episode&Fields=Overview";
  return {};
}

}  // namespace jellyfin

MovieTvResult<std::vector<MovieTvShelf>> JellyfinClient::search(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome&,
    const std::string& text, int limit, Cancel cancel) const {
  using Type = MovieTvItem::Type;
  using Layout = MovieTvShelf::Layout;
  using Reason = MovieTvError::Reason;
  const auto term = jellyfin::encode(text);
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
  for (const auto* path : {"/Items?Recursive=true&IncludeItemTypes=Movie,Series,Episode,Video,BoxSet&", "/Persons?"}) {
    auto reply = jellyfin::request(server, origin, path + params, cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& data = std::get<server_json::json>(reply);
    if (!jellyfin::window(data, 0, limit)) return MovieTvError{Reason::InvalidReply};
    for (const auto& row : server_json::array(data, "Items")) {
      auto parsed = jellyfin::item(row);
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
