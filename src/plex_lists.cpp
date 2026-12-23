// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_lists.h"

#include "plex_home.h"
#include "plex_request.h"

#include <curl/curl.h>

#include <algorithm>
#include <climits>
#include <map>
#include <utility>

namespace plex {
namespace {

using server_json::array;
using server_json::json;
using server_json::member;
using server_json::text;
using Source = MovieTvQuery::Source;
using Type = MovieTvItem::Type;
using Error = MovieTvError;
using Reason = Error::Reason;

std::string encoded(const std::string& value) {
  if (value.empty() || value.size() > 4096 || value.find('\0') != value.npos) return {};
  auto* escaped = curl_easy_escape(nullptr, value.c_str(), static_cast<int>(value.size()));
  if (!escaped) return {};
  std::string result(escaped);
  curl_free(escaped);
  return result;
}

bool knownSection(const MovieTvHome& home, const std::string& section) {
  return validId(section) && std::any_of(home.libraries.begin(), home.libraries.end(),
                                        [&](const auto& lib) { return lib.id == section; });
}

std::string picture(const json& row, const char* key) {
  auto path = text(row, key);
  return picturePath(path) ? path : std::string();
}

// Keep portraits as relative cache keys. Only these public image names
// may become an HTTPS source for the server's photo transcoder.
constexpr std::string_view kPortrait = "/portrait/";
constexpr std::string_view kHttps = "https://";

bool portrait(std::string_view name) {
  constexpr std::string_view plex = "metadata-static.plex.tv/";
  constexpr std::string_view tmdb = "image.tmdb.org/t/p/original/";
  constexpr std::string_view people = "people/";
  if (name.size() < 4 || name.substr(name.size() - 4) != ".jpg") return false;
  name.remove_suffix(4);
  if (name.substr(0, tmdb.size()) == tmdb) {
    name.remove_prefix(tmdb.size());
    constexpr auto chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    return name.size() == 27 && name.find_first_not_of(chars) == name.npos;
  }
  if (name.substr(0, plex.size()) != plex) return false;
  name.remove_prefix(plex.size());
  // The 32-digit hash is sharded by its first digit, the 24-digit id isn't.
  const bool sharded = name.size() == 2 + people.size() + 32;
  if (sharded) {
    if (name[1] != '/' || name[0] != name[2 + people.size()]) return false;
    name.remove_prefix(2);
  }
  return name.size() == people.size() + (sharded ? 32 : 24) && name.substr(0, people.size()) == people &&
         name.find_first_not_of("0123456789abcdef", people.size()) == name.npos;
}

std::string personPicture(std::string thumb) {
  if (picturePath(thumb)) return thumb;
  if (thumb.compare(0, kHttps.size(), kHttps) != 0 ||
      !portrait(std::string_view(thumb).substr(kHttps.size()))) return {};
  thumb.replace(0, kHttps.size(), kPortrait);
  return thumb;
}

constexpr std::pair<const char*, const char*> jobs[] = {
    {"Role", "actor"}, {"Director", "director"}, {"Writer", "writer"}};

void credit(MovieTvItem& item, const json& row, std::string_view job) {
  if (job == "actor") {
    item.cast = true;
    if (item.role.empty()) item.role = text(row, "role");
  }
  if (job == "director") item.director = true;
  if (job == "writer") item.writer = true;
}

// One person can have a different tag id per job and section. The name
// opens their titles across the server, even on a credit without an id.
void person(MovieTvItem& item, const json& row, const std::string& job, const std::string& section) {
  if (item.title.empty()) {
    item.type = Type::Person;
    item.title = text(row, "tag");
    item.tagKind = job;
    item.section = section;
  }
  if (item.id.empty()) item.id = id(row, "id");
  if (item.poster.empty()) item.poster = personPicture(text(row, "thumb"));
  credit(item, row, job);
}

bool supportedTag(const std::string& kind) {
  return kind == "genre" || kind == "country" || kind == "collection";
}

std::optional<MovieTvItem> tag(const json& row, const std::string& kind, const std::string& section) {
  MovieTvItem item;
  item.type = Type::Tag;
  item.title = text(row, "tag");
  item.id = id(row, "id");
  if (item.title.empty() || item.id.empty() || section.empty()) return {};
  item.tagKind = kind;
  item.section = section;
  item.poster = picture(row, "thumb");
  return item;
}

std::optional<MovieTvItem> listCard(const json& row, Type type, const std::string& section) {
  const auto kind = text(row, "type");
  if (type == Type::Collection) {
    if (kind != "collection") return {};
  } else if ((!kind.empty() && kind != "playlist") || text(row, "playlistType") != "video") {
    return {};
  }
  MovieTvItem item;
  item.type = type;
  item.id = id(row, "ratingKey");
  item.title = text(row, "title");
  if (item.id.empty() || item.title.empty()) return {};
  item.section = id(row, "librarySectionID");
  if (item.section.empty()) item.section = section;
  if (!section.empty() && item.section != section) return {};
  item.summary = text(row, "summary");
  item.poster = picture(row, "thumb");
  if (item.poster.empty()) item.poster = picture(row, "composite");
  item.landscape = picture(row, "art");
  return item;
}

int count(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end() || !it->is_number_integer() || *it < 0 || *it > INT_MAX) return -1;
  return it->get<int>();
}

struct Lists {
  const MovieTvServer& server;
  const MovieTvOrigin& origin;
  const MovieTvHome& home;
  MovieTvBrowse::Cancel cancel;

  MovieTvResult<MovieTvPage> read(Source source, std::string path, int offset, int limit,
                                 const std::string& section = {}, const std::string& playlist = {}) const;
  MovieTvResult<MovieTvPage> byName(const std::string& name, int offset, int limit) const;
  std::optional<Error> roles(const std::string& name, std::vector<MovieTvItem>& items) const;
};

MovieTvResult<MovieTvPage> Lists::read(Source source, std::string path, int offset, int limit,
                                      const std::string& section, const std::string& playlist) const {
  if (cancel) return Error{Reason::Unreachable};
  path += path.find('?') == path.npos ? '?' : '&';
  path += "X-Plex-Container-Start=" + std::to_string(offset) + "&X-Plex-Container-Size=" + std::to_string(limit);
  auto reply = request(server, origin, path, cancel);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& container = member(std::get<json>(reply), "MediaContainer");
  MovieTvPage result;
  result.offset = offset;
  result.total = count(container, "totalSize");
  const auto start = count(container, "offset");
  const auto& rows = array(container, "Metadata");
  if (result.total < 0 || (start != offset && !(offset > result.total && start == result.total)) ||
      rows.size() > size_t(std::min(limit, std::max(0, result.total - offset))) ||
      (offset < result.total && rows.empty()))
    return Error{Reason::InvalidReply};
  const auto library = id(container, "librarySectionID");
  if (!section.empty() && !library.empty() && library != section) return Error{Reason::InvalidReply};
  const auto& scope = section.empty() ? library : section;
  result.items.reserve(rows.size());
  for (const auto& row : rows) {
    std::optional<MovieTvItem> item;
    if (source == Source::Collections)
      item = listCard(row, Type::Collection, scope);
    else if (source == Source::Playlists)
      item = listCard(row, Type::Playlist, scope);
    else
      item = card(row, home, scope);
    if (!item) return Error{Reason::InvalidReply};
    if (source == Source::Playlist) {
      if (item->type != Type::Movie && item->type != Type::Video && item->type != Type::Episode)
        return Error{Reason::InvalidReply};
      const int position = offset + int(result.items.size());
      item->playlist = MovieTvPlaylistEntry{playlist, id(row, "playlistItemID"), position};
    }
    result.items.push_back(std::move(*item));
  }
  return result;
}

// Section pages truncate the cast. Read full credits only for the requested
// window. The metadata reply can omit a title or return it out of order.
std::optional<Error> Lists::roles(const std::string& name, std::vector<MovieTvItem>& items) const {
  constexpr size_t batch = 16;
  for (size_t first = 0; first < items.size(); first += batch) {
    if (cancel) return Error{Reason::Unreachable};
    const auto end = std::min(items.size(), first + batch);
    std::string path = "/library/metadata/";
    for (auto i = first; i < end; ++i) {
      if (i != first) path += ',';
      path += items[i].id;
    }
    auto reply = request(server, origin, path + "?excludeElements=Media,Image,UltraBlurColors", cancel);
    if (auto* error = std::get_if<Error>(&reply)) return *error;
    for (const auto& row : array(member(std::get<json>(reply), "MediaContainer"), "Metadata")) {
      const auto key = id(row, "ratingKey");
      auto item = std::find_if(items.begin() + first, items.begin() + end,
                               [&](const auto& i) { return i.id == key; });
      if (item == items.begin() + end) continue;
      for (auto [field, job] : jobs)
        for (const auto& entry : array(row, field))
          if (text(entry, "tag") == name) credit(*item, entry, job);
    }
  }
  return {};
}

MovieTvResult<MovieTvPage> Lists::byName(const std::string& name, int offset, int limit) const {
  const auto value = encoded(name);
  if (value.empty()) return Error{Reason::InvalidAddress};
  const auto filter = "/all?push=1&actor=" + value + "&or=1&writer=" + value +
                      "&or=1&director=" + value + "&pop=1&includeCollections=0";
  MovieTvPage result;
  result.offset = offset;
  // Concatenate in library order. Once the page is full or a section
  // returned a short prefix, the remaining sections only supply totals.
  int wanted = limit;
  for (const auto& lib : home.libraries) {
    if (lib.type == MovieTvLibrary::Type::Videos) continue;
    if (!validId(lib.id)) return Error{Reason::InvalidAddress};
    const int start = wanted ? std::max(0, offset - result.total) : 0;
    auto reply = read(Source::Person, "/library/sections/" + lib.id + filter, start, std::max(1, wanted), lib.id);
    if (auto* error = std::get_if<Error>(&reply)) return *error;
    auto& page = std::get<MovieTvPage>(reply);
    if (page.total > INT_MAX - result.total) return Error{Reason::InvalidReply};
    result.total += page.total;
    if (!wanted) continue;
    for (auto& item : page.items) result.items.push_back(std::move(item));
    wanted -= int(page.items.size());
    if (int(page.items.size()) < page.total - start) wanted = 0;
  }
  if (auto error = roles(name, result.items)) return *error;
  return result;
}

}  // namespace

std::string photoSource(const std::string& ref) {
  if (picturePath(ref)) return ref;
  if (ref.compare(0, kPortrait.size(), kPortrait) != 0) return {};
  const auto name = std::string_view(ref).substr(kPortrait.size());
  if (!portrait(name)) return {};
  return encoded(std::string(kHttps).append(name));
}

MovieTvResult<MovieTvPage> listPage(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvHome& home, const MovieTvQuery& query,
                                    int offset, int limit, MovieTvBrowse::Cancel cancel) {
  if (offset < 0 || limit <= 0 || !query.sort.empty() || !query.filters.empty())
    return Error{Reason::InvalidAddress};
  Lists lists{server, origin, home, cancel};
  if (query.source == Source::Person) return lists.byName(query.name, offset, limit);
  if (query.source == Source::Playlists && query.id.empty())
    return lists.read(query.source, "/playlists?playlistType=video&type=15", offset, limit);
  if (!validId(query.id)) return Error{Reason::InvalidAddress};
  if (query.source == Source::Playlist)
    return lists.read(query.source, "/playlists/" + query.id + "/items", offset, limit, {}, query.id);
  if (query.source == Source::Collections && knownSection(home, query.id))
    return lists.read(query.source, "/library/sections/" + query.id + "/collections", offset, limit, query.id);
  if (query.source == Source::Collection)
    return lists.read(query.source, "/library/collections/" + query.id + "/children", offset, limit);
  if (query.source != Source::Tag || !supportedTag(query.tagKind) || !knownSection(home, query.section))
    return Error{Reason::InvalidAddress};
  const auto section = "/library/sections/" + query.section;
  // A collection tag's id is a facet, not a ratingKey. Resolve it on
  // opening so a search needs one request and we keep custom child order.
  if (query.tagKind == "collection" && !query.name.empty()) {
    const auto value = encoded(query.name);
    if (value.empty()) return Error{Reason::InvalidAddress};
    auto reply = lists.read(Source::Collections, section + "/collections?title%3D=" + value, 0, 2, query.section);
    if (auto* error = std::get_if<Error>(&reply)) return *error;
    const auto& matches = std::get<MovieTvPage>(reply);
    if (matches.total == 1 && matches.items.front().title == query.name)
      return lists.read(Source::Collection, "/library/collections/" + matches.items.front().id + "/children",
                        offset, limit);
  }
  return lists.read(query.source, section + "/all?" + query.tagKind + "=" + query.id + "&includeCollections=0",
                    offset, limit, query.section);
}

void credits(MovieTvTitle& title, const json& row) {
  if (auto section = id(row, "librarySectionID"); !section.empty()) title.item.section = std::move(section);
  if (title.item.type != Type::Movie && title.item.type != Type::Show) return;
  std::map<std::string, size_t> names;
  for (auto [field, job] : jobs) {
    for (const auto& entry : array(row, field)) {
      const auto name = text(entry, "tag");
      if (name.empty()) continue;
      auto [it, added] = names.emplace(name, title.people.size());
      if (added) title.people.emplace_back();
      person(title.people[it->second], entry, job, title.item.section);
    }
  }
  for (auto [field, kind] : {std::pair{"Genre", "genre"}, {"Country", "country"}, {"Collection", "collection"}})
    for (const auto& entry : array(row, field))
      if (auto item = tag(entry, kind, title.item.section)) title.tags.push_back(std::move(*item));
}

MovieTvResult<std::vector<MovieTvShelf>> search(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const MovieTvHome& home, const std::string& term,
                                               int limit, MovieTvBrowse::Cancel cancel) {
  const auto value = encoded(term);
  if (value.empty() || limit <= 0) return Error{Reason::InvalidAddress};
  if (cancel) return Error{Reason::Unreachable};
  // Container paging selects hubs, not hits. Each edit replaces the top
  // results, whose order can change even when only the limit changes.
  auto reply = request(server, origin, "/hubs/search?query=" + value + "&limit=" + std::to_string(limit), cancel);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& container = member(std::get<json>(reply), "MediaContainer");
  const auto& hubs = array(container, "Hub");
  if (hubs.empty() && count(container, "size") != 0) return Error{Reason::InvalidReply};
  std::vector<MovieTvShelf> result;
  std::map<std::string, std::pair<size_t, size_t>> names;
  for (const auto& hub : hubs) {
    const auto kind = text(hub, "type");
    const auto title = text(hub, "title");
    if (title.empty()) continue;
    auto& shelf = result.emplace_back();
    shelf.id = kind;
    shelf.title = title;
    if (kind == "episode") shelf.layout = MovieTvShelf::Layout::Wide;
    if (kind == "movie" || kind == "show" || kind == "episode" || kind == "playlist" || kind == "collection") {
      for (const auto& row : array(hub, "Metadata")) {
        if (shelf.items.size() == size_t(limit)) break;
        if (kind != "playlist" && text(row, "type") != kind) continue;
        std::optional<MovieTvItem> item;
        if (kind == "playlist" || kind == "collection")
          item = listCard(row, kind == "playlist" ? Type::Playlist : Type::Collection, {});
        else
          item = card(row, home);
        if (item) shelf.items.push_back(std::move(*item));
      }
    }
    const bool people = kind == "actor" || kind == "director" || kind == "writer";
    if (people || supportedTag(kind)) {
      for (const auto& row : array(hub, "Directory")) {
        if (shelf.items.size() == size_t(limit)) break;
        const auto section = id(row, "librarySectionID");
        if (people) {
          const auto name = text(row, "tag");
          if (name.empty()) continue;
          auto [it, added] = names.emplace(name, std::pair{result.size() - 1, shelf.items.size()});
          if (added) shelf.items.emplace_back();
          const auto [group, index] = it->second;
          person(result[group].items[index], row, kind, section);
        } else if (knownSection(home, section)) {
          if (auto item = tag(row, kind, section)) shelf.items.push_back(std::move(*item));
        }
      }
    }
    if (shelf.items.empty()) result.pop_back();
  }
  return result;
}

}  // namespace plex
