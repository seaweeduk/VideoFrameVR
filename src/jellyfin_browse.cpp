#include "jellyfin_browse.h"

#include "jellyfin_client.h"
#include "jellyfin_items.h"
#include "jellyfin_request.h"

#include <algorithm>
#include <climits>

namespace jellyfin {
namespace {

using server_json::array;
using server_json::json;
using server_json::text;
using Source = MovieTvQuery::Source;
using Library = MovieTvLibrary::Type;
using Type = MovieTvItem::Type;
using Reason = MovieTvError::Reason;

int count(const json& data, const char* field) {
  const auto it = data.find(field);
  if (it == data.end() || !it->is_number_integer() || *it < 0 || *it > INT_MAX) return -1;
  return it->get<int>();
}

bool folderItem(Type card) {
  return card == Type::Folder || card == Type::Movie || card == Type::Show ||
         card == Type::Video || card == Type::Season || card == Type::Episode;
}

bool matches(Library type, Type card) {
  switch (type) {
    case Library::Movies: return card == Type::Movie;
    case Library::Shows: return card == Type::Show;
    case Library::Videos: return card == Type::Video;
    case Library::Folders: return card == Type::Folder;
    case Library::Mixed: return folderItem(card);
  }
  return false;
}

// The Folders root can also contain music and special views. Restrict
// that page on the server so its count and offsets still describe the grid.
std::string folders(const MovieTvHome& home, const std::string& root) {
  std::string ids;
  for (const auto& lib : home.libraries) {
    if (lib.type == Library::Folders) continue;
    if (!ids.empty()) ids += ',';
    ids += lib.id;
  }
  if (ids.empty()) return {};
  return "/Items?Recursive=false&IncludeItemTypes=CollectionFolder&ParentId=" + root + "&Ids=" + ids;
}

bool prepare(MovieTvItem& card, const json& row, const MovieTvQuery& query, int offset,
             const MovieTvHome& home) {
  // A mixed list can contain a virtual episode. Keep its disabled slot so
  // its neighbours and the server's page offsets still agree.
  const auto listed = card.type == Type::Unsupported && text(row, "Type") == "Episode" ? Type::Episode : card.type;
  switch (query.source) {
    case Source::Library: {
      const auto* lib = library(home, query.id);
      if (!lib || !matches(lib->type, listed)) return false;
      card.section = query.id;
      if (lib->type == Library::Folders) {
        const auto* child = library(home, card.id);
        return child && child->type != Library::Folders;
      }
      return true;
    }
    case Source::Folder: return folderItem(listed);
    // ParentId scopes the displayed group. Its rows retain their physical
    // parent IDs, including merged folders and specials aired in a season.
    case Source::Seasons: return card.type == Type::Season;
    case Source::Episodes: return card.type == Type::Episode;
    case Source::Collections:
      card.section = query.id;
      return card.type == Type::Collection;
    case Source::Collection:
      return listed == Type::Movie || listed == Type::Show || listed == Type::Video || listed == Type::Episode;
    case Source::Playlists: return card.type == Type::Playlist && text(row, "MediaType") == "Video";
    case Source::Playlist:
      // A video playlist may contain audio. The child route ignores both
      // media and type filters. Keep every occurrence, including duplicates.
      if (card.type != Type::Movie && card.type != Type::Video && card.type != Type::Episode) {
        card.type = Type::Unsupported;
        card.playbackAllowed = false;
      }
      card.playlist = MovieTvPlaylistEntry{query.id, text(row, "PlaylistItemId"), offset};
      return true;
    case Source::Person:
      for (const auto& person : array(row, "People"))
        if (text(person, "Id") == query.id) credit(card, person);
      return card.type == Type::Movie || card.type == Type::Show;
    case Source::Tag: return card.type == Type::Movie || card.type == Type::Show;
    case Source::Credits: return false;
  }
  return false;
}

}  // namespace

const MovieTvLibrary* library(const MovieTvHome& home, const std::string& id) {
  if (key(id))
    for (const auto& lib : home.libraries)
      if (lib.id == id) return &lib;
  return nullptr;
}

std::optional<int> window(const json& data, int offset, int limit) {
  const int total = count(data, "TotalRecordCount");
  const auto rows = data.find("Items");
  if (total < 0 || count(data, "StartIndex") != offset || rows == data.end() || !rows->is_array() ||
      rows->size() > size_t(std::min(limit, std::max(0, total - offset))) ||
      (offset < total && rows->empty())) return {};
  return total;
}

}  // namespace jellyfin

MovieTvResult<MovieTvPage> JellyfinClient::page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                const MovieTvHome& home, const MovieTvQuery& query,
                                                int offset, int limit, Cancel cancel) const {
  using namespace jellyfin;
  if (offset < 0 || limit < 1) return MovieTvError{Reason::InvalidAddress};
  MovieTvPage page;
  page.offset = offset;
  std::string path;
  if (query.source == Source::Library) {
    const auto* lib = library(home, query.id);
    if (!lib) return MovieTvError{Reason::InvalidAddress};
    if (lib->type == Library::Folders || lib->type == Library::Mixed) {
      if (!query.filters.empty() || !query.sort.empty()) return MovieTvError{Reason::InvalidAddress};
      path = lib->type == Library::Folders ? folders(home, query.id) : listPath(home, {Source::Folder, query.id});
      if (path.empty()) return page;
    } else {
      auto route = libraryPath(lib->type, query, page);
      if (auto* error = std::get_if<MovieTvError>(&route)) return *error;
      path = std::get<std::string>(std::move(route));
      if (path.empty()) return page;  // disjoint year and decade choices
    }
  } else {
    path = listPath(home, query);
  }
  if (path.empty()) return MovieTvError{Reason::InvalidAddress};
  path += "&StartIndex=" + std::to_string(offset) + "&Limit=" + std::to_string(limit);
  auto reply = request(server, origin, path, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& data = std::get<json>(reply);
  const auto total = window(data, offset, limit);
  if (!total) return MovieTvError{Reason::InvalidReply};
  page.total = *total;
  for (const auto& row : array(data, "Items")) {
    auto result = item(row);
    auto* card = std::get_if<MovieTvItem>(&result);
    if (!card || !prepare(*card, row, query, offset + int(page.items.size()), home))
      return MovieTvError{Reason::InvalidReply};
    page.items.push_back(std::move(*card));
  }
  return page;
}

MovieTvResult<std::vector<MovieTvLetter>> JellyfinClient::letters(
    const MovieTvServer&, const MovieTvOrigin&, const MovieTvHome&, const MovieTvQuery&, Cancel) const {
  return std::vector<MovieTvLetter>{};
}
