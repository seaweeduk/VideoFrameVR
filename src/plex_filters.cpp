// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_filters.h"

#include "plex_home.h"
#include "plex_request.h"
#include "strings.h"

#include <glib.h>

#include <algorithm>
#include <climits>
#include <iterator>

namespace plex {
namespace {

using server_json::array;
using server_json::json;
using server_json::member;
using server_json::text;
using Library = MovieTvLibrary::Type;
using Mode = MovieTvFilter::Mode;
using Reason = MovieTvError::Reason;
using S = MovieTvStrings;

// Plex advertises movie controls for personal clips and silently ignores
// some fields on shows. Use the same verified set for the menu and requests.
enum class Scope { All, MoviesAndShows, Movies, Shows };

bool supports(Library library, Scope scope) {
  return scope == Scope::All || (scope == Scope::MoviesAndShows && library != Library::Videos) ||
         (scope == Scope::Movies && library == Library::Movies) ||
         (scope == Scope::Shows && library == Library::Shows);
}

struct Sort {
  const char* key;
  Scope scope;
  MovieTvLabel label = nullptr;
};

constexpr Sort kSorts[] = {
    {"titleSort", Scope::All},
    {"year", Scope::MoviesAndShows, &S::year},
    {"originallyAvailableAt", Scope::MoviesAndShows},
    {"addedAt", Scope::MoviesAndShows},
    {"episode.addedAt", Scope::Shows, &S::latestEpisode},
    {"lastViewedAt", Scope::MoviesAndShows},
    {"rating", Scope::MoviesAndShows, &S::critics},
    {"audienceRating", Scope::MoviesAndShows, &S::audience},
    {"userRating", Scope::MoviesAndShows, &S::yourRating},
    {"contentRating", Scope::MoviesAndShows, &S::ageRating},
    {"viewCount", Scope::MoviesAndShows, &S::mostPlayed},
    {"unviewedLeafCount", Scope::Shows},
    {"duration", Scope::Movies},
    {"viewOffset", Scope::Movies},
    {"mediaHeight", Scope::Movies, &S::resolution},
    {"mediaBitrate", Scope::Movies},
    {"random", Scope::MoviesAndShows, &S::random},
};

struct Filter {
  const char* key;
  Scope scope;
  MovieTvLabel label;
  Mode mode = Mode::Many;
  bool media = false;  // on shows, ask for episode choices and filter by episode.<key>
};

constexpr Filter kFilters[] = {
    {"watch", Scope::All, &S::watchStatus, Mode::One},
    {"userRating", Scope::MoviesAndShows, &S::yourRating, Mode::One},
    {"genre", Scope::MoviesAndShows, &S::genre},
    {"year", Scope::All, &S::year},
    {"decade", Scope::All, &S::decade},
    {"contentRating", Scope::MoviesAndShows, &S::ageRating},
    {"rating", Scope::MoviesAndShows, &S::scoreAtLeast, Mode::One},
    {"collection", Scope::Movies, &S::collections},
    {"studio", Scope::MoviesAndShows, &S::studio},
    {"network", Scope::Shows, &S::network},
    {"country", Scope::MoviesAndShows, &S::country},
    {"actor", Scope::MoviesAndShows, &S::cast},
    {"director", Scope::Movies, nullptr},
    {"writer", Scope::Movies, nullptr},
    {"resolution", Scope::All, &S::resolution, Mode::Many, true},
    {"hdr", Scope::Movies, nullptr, Mode::Toggle},
    {"atmos", Scope::MoviesAndShows, nullptr, Mode::Toggle, true},
    {"audioLanguage", Scope::MoviesAndShows, &S::soundLanguage, Mode::Many, true},
    {"subtitleLanguage", Scope::MoviesAndShows, &S::subtitleLanguage, Mode::Many, true},
    {"videoCodec", Scope::All, &S::videoCodec, Mode::Many, true},
    {"audioCodec", Scope::All, &S::audioCodec, Mode::Many, true},
    {"subtitleCodec", Scope::MoviesAndShows, &S::subtitleCodec, Mode::Many, true},
    {"unmatched", Scope::MoviesAndShows, &S::unmatched, Mode::Toggle},
};

const Filter* findFilter(Library library, const std::string& key) {
  for (const auto& filter : kFilters)
    if (key == filter.key && supports(library, filter.scope)) return &filter;
  return nullptr;
}

const MovieTvLibrary* findLibrary(const MovieTvHome& home, const MovieTvQuery& query) {
  if (query.source == MovieTvQuery::Source::Library && validId(query.id))
    for (const auto& library : home.libraries)
      if (library.id == query.id) return &library;
  return nullptr;
}

std::string escaped(const std::string& value) {
  auto* encoded = g_uri_escape_string(value.c_str(), nullptr, false);
  std::string result(encoded);
  g_free(encoded);
  return result;
}

bool validChoice(const std::string& value) {
  // No verified way to distinguish a literal comma from the OR separator.
  return !value.empty() && value.find(',') == value.npos && value.find('\0') == value.npos;
}

bool appendFilter(std::string& path, Library library, const std::string& key,
                  const std::vector<std::string>& values) {
  const auto* filter = findFilter(library, key);
  if (!filter || values.empty() || (filter->mode != Mode::Many && values.size() != 1)) return false;
  const bool shows = library == Library::Shows;
  std::string name = shows && filter->media ? "episode." + key : key;
  std::string value = values.front();
  if (key == "watch") {
    if (value == "inProgress" && library != Library::Videos) {
      name = shows ? "episode.inProgress" : "inProgress";
      value = "1";
    } else if (value == "watched" || value == "unwatched") {
      name = shows ? "unwatchedLeaves" : "unwatched";
      value = value == "watched" ? "0" : "1";
    } else {
      return false;
    }
  } else if (key == "rating" || key == "userRating") {
    // One '>' in the parameter name means inclusive. Unrated is an exact match.
    if (value == "10" || (value.size() == 1 && value[0] >= '1' && value[0] <= '9'))
      name += '>';
    else if (key != "userRating" || value != "-1")
      return false;
  } else if (filter->mode == Mode::Toggle) {
    if (value != "1") return false;
  } else {
    if (key == "studio") name += '=';  // exact name rather than substring
    value.clear();
    for (const auto& choice : values) {
      if (!validChoice(choice)) return false;
      if (!value.empty()) value += ',';
      value += choice;
    }
  }
  path += escaped(name) + "=" + escaped(value) + "&";
  return true;
}

std::string section(const MovieTvLibrary& library) {
  return "/library/sections/" + library.id + "/";
}

const char* gridType(Library library) { return library == Library::Shows ? "2" : "1"; }

enum class GridRequest { FirstPage, More, Letters };

MovieTvResult<std::string> gridPath(const MovieTvLibrary& library, const MovieTvQuery& query,
                                    GridRequest request) {
  const bool letters = request == GridRequest::Letters;
  std::string path = section(library) + (letters ? "firstCharacter?type=" : "all?type=") +
                     gridType(library.type) + "&includeCollections=0&";
  if (request == GridRequest::FirstPage) path += "includeMeta=1&includeAdvanced=1&";
  for (const auto& [key, values] : query.filters)
    if (!appendFilter(path, library.type, key, values)) return MovieTvError{Reason::InvalidAddress};

  const std::string sort = letters || query.sort.empty() ? "titleSort" : query.sort;
  if (std::none_of(std::begin(kSorts), std::end(kSorts), [&](const auto& field) {
        return field.key == sort && supports(library.type, field.scope);
      }))
    return MovieTvError{Reason::InvalidAddress};
  std::string order = sort + (!letters && (query.descending || sort == "random") ? ":desc" : ":asc");
  if (sort == "addedAt" || sort == "userRating") order += ",titleSort:asc";
  return path + "sort=" + escaped(order) + (letters ? "" : "&");
}

std::vector<MovieTvChoice> fixedChoices(Library library, const std::string& key) {
  std::vector<MovieTvChoice> result;
  if (key == "watch") {
    result.push_back({"unwatched", {}, &S::notWatched});
    if (library != Library::Videos) result.push_back({"inProgress", {}, &S::inProgress});
    result.push_back({"watched", {}, &S::watched});
  } else if (key == "userRating") {
    result = {{"8", {}, &S::fourStarsUp}, {"6", {}, &S::threeStarsUp},
              {"1", {}, &S::anyRating}, {"-1", {}, &S::unrated}};
  } else if (key == "rating") {
    for (int score = 10; score >= 1; --score)
      result.push_back({std::to_string(score), std::to_string(score)});
  }
  return result;
}

int count(const json& row, const char* key, int missing = -1) {
  const auto it = row.find(key);
  if (it == row.end()) return missing;
  if (!it->is_number_integer() || it->get<uint64_t>() > INT_MAX) return -1;
  return it->get<int>();
}

std::string choiceId(const json& row, const std::string& filter) {
  // Studio keys can be double-escaped and fastKey can contain raw ampersands.
  if (filter == "studio") return text(row, "title");
  auto key = text(row, "key");
  if (filter == "contentRating" && key.find('%') != key.npos) {
    auto* decoded = g_uri_unescape_string(key.c_str(), nullptr);
    if (!decoded) return {};
    key = decoded;
    g_free(decoded);
  }
  return key;
}

}  // namespace

MovieTvResult<std::string> libraryPath(const MovieTvLibrary& library, const MovieTvQuery& query, int offset) {
  if (query.source != MovieTvQuery::Source::Library || !validId(query.id) || query.id != library.id || offset < 0)
    return MovieTvError{Reason::InvalidAddress};
  return gridPath(library, query, offset == 0 ? GridRequest::FirstPage : GridRequest::More);
}

void describe(MovieTvPage& page, const json& container, const MovieTvLibrary& library) {
  if (page.offset != 0) return;
  const auto kind = library.type;
  const json* descriptor = nullptr;
  const json* episode = nullptr;
  for (const auto& row : array(member(container, "Meta"), "Type")) {
    const auto name = text(row, "type");
    if (name == "episode") episode = &row;
    if (name != (kind == Library::Shows ? "show" : "movie")) continue;
    const auto subtype = text(row, "subtype");
    if (kind == Library::Videos ? subtype == "clip" : subtype.empty()) descriptor = &row;
  }
  if (!descriptor) return;
  for (const auto& field : kSorts) {
    if (!supports(kind, field.scope)) continue;
    MovieTvSort sort{field.key};
    sort.label = field.label;
    sort.alphabetic = sort.id == "titleSort";
    sort.random = sort.id == "random";
    for (const auto& row : array(*descriptor, "Sort")) {
      if (text(row, "key") != sort.id) continue;
      sort.title = text(row, "title");
      sort.descending = text(row, "defaultDirection") == "desc";
      break;
    }
    // Plex omits play count from the advertised show sorts.
    if (kind == Library::Shows && sort.id == "viewCount" && sort.title.empty())
      sort.descending = true;
    else if (sort.title.empty())
      continue;
    page.sorts.push_back(std::move(sort));
  }
  for (const auto& field : kFilters) {
    if (!supports(kind, field.scope)) continue;
    MovieTvFilter filter{field.key, {}, field.mode, field.label};
    const auto* source = kind == Library::Shows && field.media ? episode : descriptor;
    if (source)
      for (const auto& row : array(*source, "Filter"))
        if (text(row, "filter") == filter.id) {
          filter.title = text(row, "title");
          break;
        }
    // Watch status combines several fields. Neither score nor show decade
    // needs a matching Filter entry in the server's description.
    if (field.mode == Mode::One)
      filter.choices = fixedChoices(kind, filter.id);
    else if (filter.title.empty() && !(kind == Library::Shows && filter.id == "decade"))
      continue;
    page.filters.push_back(std::move(filter));
  }
}

MovieTvResult<std::vector<MovieTvLetter>> letters(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const MovieTvQuery& query,
                                                  MovieTvBrowse::Cancel cancel) {
  const auto* library = findLibrary(home, query);
  if (!library) return MovieTvError{Reason::InvalidAddress};
  if (cancel) return MovieTvError{Reason::Unreachable};
  auto path = gridPath(*library, query, GridRequest::Letters);
  if (auto* error = std::get_if<MovieTvError>(&path)) return *error;
  auto reply = request(server, origin, std::get<std::string>(path), cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& container = member(std::get<json>(reply), "MediaContainer");
  const auto& rows = array(container, "Directory");
  if (count(container, "size") != int(rows.size())) return MovieTvError{Reason::InvalidReply};
  std::vector<MovieTvLetter> result;
  int total = 0;
  for (const auto& row : rows) {
    MovieTvLetter letter{text(row, "title"), count(row, "size")};
    if (letter.title.empty() || letter.count <= 0 || letter.count > INT_MAX - total)
      return MovieTvError{Reason::InvalidReply};
    total += letter.count;
    result.push_back(std::move(letter));
  }
  return result;
}

MovieTvResult<std::vector<MovieTvChoice>> choices(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const MovieTvQuery& query,
                                                  const std::string& filter, MovieTvBrowse::Cancel cancel) {
  const auto* library = findLibrary(home, query);
  const auto* field = library ? findFilter(library->type, filter) : nullptr;
  if (!field || field->mode != Mode::Many) return MovieTvError{Reason::InvalidAddress};
  // Always use a local route and the whole facet so the next choice can
  // broaden the first. Show media conditions can match different episodes.
  const auto* scope = library->type == Library::Shows && field->media ? "4" : gridType(library->type);
  const auto path = section(*library) + field->key + "?type=" + scope +
                    "&X-Plex-Container-Size=500&X-Plex-Container-Start=";
  std::vector<MovieTvChoice> result;
  int offset = 0;
  while (!cancel) {
    auto reply = request(server, origin, path + std::to_string(offset), cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& container = member(std::get<json>(reply), "MediaContainer");
    const auto& rows = array(container, "Directory");
    const int size = count(container, "size");
    const int total = count(container, "totalSize", size);
    if (count(container, "offset", 0) != offset || size != int(rows.size()) || total < offset ||
        size > total - offset || (!size && total != offset))
      return MovieTvError{Reason::InvalidReply};
    for (const auto& row : rows) {
      auto key = choiceId(row, filter);
      auto title = text(row, "title");
      if (validChoice(key) && !title.empty()) result.push_back({std::move(key), std::move(title)});
    }
    offset += size;
    if (offset == total) return result;
  }
  return MovieTvError{Reason::Unreachable};
}

}  // namespace plex
