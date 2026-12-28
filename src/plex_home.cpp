// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_home.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace plex {
namespace {

using server_json::array;
using server_json::json;
using server_json::number;
using server_json::text;
using Type = MovieTvItem::Type;
using Layout = MovieTvShelf::Layout;

bool digits(std::string_view s) {
  return !s.empty() && s.size() <= 20 && s.find_first_not_of("0123456789") == s.npos;
}

std::string image(const json& row, const char* key) {
  auto path = text(row, key);
  return picturePath(path) ? path : std::string();
}

std::optional<MovieTvLibrary> library(const json& row) {
  MovieTvLibrary lib;
  lib.id = id(row, "key");
  lib.title = text(row, "title");
  if (lib.id.empty() || lib.title.empty()) return {};
  const auto kind = text(row, "type");
  if (kind == "show")
    lib.type = MovieTvLibrary::Type::Shows;
  else if (kind == "movie") {
    const auto agent = text(row, "agent");
    if (agent == "com.plexapp.agents.none" || agent == "tv.plex.agents.none")
      lib.type = MovieTvLibrary::Type::Videos;
  } else
    return {};
  return lib;
}

}  // namespace

bool validId(std::string_view value) {
  constexpr auto allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
  return !value.empty() && value.size() <= 128 && value.front() != '-' && value != "0" &&
         value.find_first_not_of(allowed) == value.npos;
}

std::string id(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end()) return {};
  auto value = it->is_number_integer() ? it->dump() : text(row, key);
  return validId(value) ? value : std::string();
}

std::optional<MovieTvItem> card(const json& row, const MovieTvHome& home, const std::string& section) {
  MovieTvItem item;
  item.id = id(row, "ratingKey");
  item.title = text(row, "title");
  item.sortTitle = text(row, "titleSort");
  if (item.id.empty() || item.title.empty()) return {};
  const auto kind = text(row, "type");
  auto libraryId = id(row, "librarySectionID");
  if (libraryId.empty()) libraryId = section;
  if (!section.empty() && libraryId != section) return {};
  item.section = libraryId;
  if (kind == "movie") {
    for (const auto& lib : home.libraries)
      if (lib.id == libraryId && lib.type == MovieTvLibrary::Type::Videos) item.type = Type::Video;
  } else if (kind == "show") {
    item.type = Type::Show;
  } else if (kind == "season" || kind == "episode") {
    const bool episode = kind == "episode";
    item.type = episode ? Type::Episode : Type::Season;
    item.showId = id(row, episode ? "grandparentRatingKey" : "parentRatingKey");
    if (item.showId.empty()) return {};
    item.showTitle = text(row, episode ? "grandparentTitle" : "parentTitle");
    item.season = number<int>(row, episode ? "parentIndex" : "index");
    if (episode) {
      item.seasonId = id(row, "parentRatingKey");
      if (item.seasonId.empty()) return {};
      item.episode = number<int>(row, "index");
    }
  } else {
    return {};
  }
  item.year = number<int>(row, "year");
  item.summary = text(row, "summary");
  item.date = text(row, "originallyAvailableAt");
  const auto rating = number<double>(row, "userRating");
  if (rating > 0 && rating <= 10) item.userRating = static_cast<float>(rating / 2);
  item.duration = std::max(0., number<double>(row, "duration")) / 1000;
  item.position = std::max(0., number<double>(row, "viewOffset")) / 1000;
  if (item.type == Type::Season || item.type == Type::Show) {
    const auto leaves = number<int>(row, "leafCount");
    item.watched = leaves > 0 && number<int>(row, "viewedLeafCount") >= leaves;
  } else {
    item.watched = number<int>(row, "viewCount") > 0;
  }
  // An episode's thumb is a still. Its show's thumb fits a poster row.
  if (item.type == Type::Episode) {
    item.landscape = image(row, "thumb");
    item.poster = image(row, "grandparentThumb");
  } else {
    item.poster = image(row, "thumb");
  }
  if (item.poster.empty()) item.poster = image(row, "parentThumb");
  if (item.landscape.empty()) item.landscape = image(row, "art");
  return item;
}

namespace {

Layout layout(const MovieTvShelf& shelf) {
  if (shelf.id == "home.continue") return Layout::Continue;
  if (shelf.id == "home.movies.recent") return Layout::RecentMovies;
  if (shelf.id == "home.television.recent") return Layout::RecentShows;
  const bool wide = std::all_of(shelf.items.begin(), shelf.items.end(), [](const MovieTvItem& item) {
    return item.type == Type::Episode || item.type == Type::Video;
  });
  return wide ? Layout::Wide : Layout::Posters;
}

int priority(Layout layout) {
  if (layout == Layout::Continue) return 0;
  if (layout == Layout::RecentMovies) return 1;
  if (layout == Layout::RecentShows) return 2;
  return 3;
}

}  // namespace

// Local metadata images, optionally with the server's revision number.
// Only people can also supply a portrait URL (see plex_lists.cpp).
bool picturePath(std::string_view ref) {
  constexpr std::string_view prefix = "/library/metadata/";
  if (ref.substr(0, prefix.size()) != prefix) return false;
  ref.remove_prefix(prefix.size());
  const auto slash = ref.find('/');
  if (slash == ref.npos || !digits(ref.substr(0, slash)) || ref.front() == '0') return false;
  ref.remove_prefix(slash + 1);
  const auto revision = ref.find('/');
  const auto kind = ref.substr(0, revision);
  return (kind == "thumb" || kind == "art") && (revision == ref.npos || digits(ref.substr(revision + 1)));
}

MovieTvHome home(const json& sections, const json& hubs) {
  MovieTvHome result;
  for (const auto& row : array(sections, "Directory"))
    if (auto lib = library(row)) result.libraries.push_back(std::move(*lib));
  for (const auto& hub : array(hubs, "Hub")) {
    MovieTvShelf shelf;
    shelf.id = text(hub, "hubIdentifier");
    shelf.title = text(hub, "title");
    constexpr auto allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
    if (shelf.id.empty() || shelf.id.size() > 256 || shelf.id.front() == '.' ||
        shelf.id.find_first_not_of(allowed) != std::string::npos || shelf.title.empty())
      continue;
    for (const auto& row : array(hub, "Metadata"))
      if (auto item = card(row, result)) shelf.items.push_back(std::move(*item));
    if (shelf.items.empty()) continue;
    shelf.layout = layout(shelf);
    result.shelves.push_back(std::move(shelf));
  }
  std::stable_sort(result.shelves.begin(), result.shelves.end(), [](const auto& a, const auto& b) {
    return priority(a.layout) < priority(b.layout);
  });
  return result;
}

static bool downloadFlags(const json& row) {
  for (const auto* key : {"allowDownload", "allowDownloads"})
    if (row.contains(key) && !server_json::flag(row, key)) return false;
  return true;
}

bool permitsDownload(const json& row) {
  return downloadFlags(row) && (!row.contains("allowSync") || server_json::flag(row, "allowSync"));
}

std::vector<std::string> downloadSections(const json& sections, const json& providers, bool shared) {
  if (!downloadFlags(sections) || !permitsDownload(providers)) return {};
  // Plex can set allowSync=false on the list while allowing downloads
  // from individual libraries. Require a positive flag on that section.
  const auto sync = sections.find("allowSync");
  if (sync != sections.end() && !sync->is_boolean()) return {};
  const json* libraryProvider = nullptr;
  for (const auto& row : array(providers, "MediaProvider")) {
    if (text(row, "identifier") != "com.plexapp.plugins.library") continue;
    if (libraryProvider || !permitsDownload(row)) return {};
    libraryProvider = &row;
  }
  if (!libraryProvider) return {};
  // Plex can grant downloads on a library while advertising only "stream".
  const auto protocols = "," + text(*libraryProvider, "protocols") + ",";
  const bool requireSectionSync = shared || (sync != sections.end() && !sync->get<bool>()) ||
                                  protocols.find(",download,") == protocols.npos;

  bool subscribed = false;
  std::map<std::string, const json*> directories;
  for (const auto& feature : array(*libraryProvider, "Feature")) {
    const auto type = text(feature, "type");
    if (type == "subscribe" && text(feature, "flavor") == "download") {
      if ((shared && subscribed) || !permitsDownload(feature)) return {};
      subscribed = true;
    }
    if (type != "content") continue;
    if (!permitsDownload(feature)) return {};
    for (const auto& dir : array(feature, "Directory")) {
      const auto key = id(dir, "id");
      if (!key.empty() && !directories.emplace(key, &dir).second) directories[key] = nullptr;
    }
  }
  if (!subscribed) return {};
  std::vector<std::string> result;
  std::set<std::string> seen;
  for (const auto& section : array(sections, "Directory")) {
    const auto key = id(section, "key");
    const auto it = directories.find(key);
    if (it == directories.end() || !it->second) continue;
    if (!seen.insert(key).second) return {};
    if (!library(section) || !permitsDownload(section)) continue;
    if (requireSectionSync && !server_json::flag(section, "allowSync")) continue;
    const auto& dir = *it->second;
    const auto uuid = text(section, "uuid");
    if (!uuid.empty() && text(dir, "uuid") == uuid && text(dir, "type") == text(section, "type") &&
        text(dir, "key") == "/library/sections/" + key && permitsDownload(dir))
      result.push_back(key);
  }
  return result;
}

}  // namespace plex
