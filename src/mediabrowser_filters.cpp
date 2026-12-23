// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"
#include "mediabrowser_items.h"
#include "strings.h"

#include <algorithm>
#include <set>

namespace mediabrowser {
namespace {

using Library = MovieTvLibrary::Type;
using Mode = MovieTvFilter::Mode;
using Reason = MovieTvError::Reason;
using S = MovieTvStrings;
using Choices = std::vector<MovieTvChoice>;
using server_json::json;
using server_json::text;

std::string scope(Library type, const std::string& id) {
  const char* kind = type == Library::Movies ? "Movie" : type == Library::Shows ? "Series" : "Video";
  return "ParentId=" + id + "&IncludeItemTypes=" + kind;
}

void options(const Filters& supported, Library type, MovieTvPage& page) {
  const bool movies = type == Library::Movies;
  const bool shows = type == Library::Shows;
  const bool fileFilters = !shows || supported.seriesFiles;
  const bool extended = movies || supported.extendedOrder;
  auto sort = [&](const char* id, MovieTvLabel label, bool descending = true) {
    page.sorts.push_back({id, {}, descending, label == &S::sortTitle, label == &S::random, label});
  };
  sort("SortName", &S::sortTitle, false);
  if (extended && (movies || shows)) sort("PremiereDate", &S::releaseDate);
  sort("DateCreated", &S::dateAdded);
  if (extended && shows) sort("DateLastContentAdded", &S::latestEpisode);
  if (movies) sort("DatePlayed", &S::dateWatched);
  if (extended) sort("Runtime", &S::runtime);
  if (movies && supported.resolutionSort) sort("Resolution", &S::resolution);
  if (movies) sort("CriticRating", &S::critics);
  if (extended && (movies || shows)) {
    sort("CommunityRating", &S::audience);
    sort("OfficialRating", &S::ageRating, false);
  }
  if (movies) sort("PlayCount", &S::mostPlayed);
  sort("Random", &S::random, false);

  auto filter = [&](const char* id, MovieTvLabel label, Mode mode = Mode::Many, Choices choices = {}) {
    page.filters.push_back({id, {}, mode, label, std::move(choices)});
  };
  Choices watch{{"IsUnplayed", {}, &S::notWatched}};
  if (fileFilters) watch.push_back({"IsResumable", {}, &S::inProgress});
  watch.push_back({"IsPlayed", {}, &S::watched});
  filter("watch", &S::watchStatus, Mode::One, std::move(watch));
  filter("favorites", &S::favorites, Mode::Toggle);
  if (type == Library::Videos) {
    filter("Is4K", &S::fourK, Mode::Toggle);
    if (supported.streamTypes) {
      filter("VideoCodecs", &S::videoCodec);
      filter("AudioCodecs", &S::audioCodec);
    }
    return;
  }
  filter("Genres", &S::genre);
  filter("Years", &S::year);
  filter("decade", &S::decade);
  filter("OfficialRatings", &S::ageRating);
  if (fileFilters)
    filter("resolution", &S::resolution, Mode::One,
           {{"SD", {}, &S::sd}, {"HD", {}, &S::hd}, {"4K", {}, &S::fourK}});
  filter("StudioIds", &S::studio);
  if (fileFilters) {
    filter("AudioLanguages", &S::soundLanguage);
    filter("SubtitleLanguages", &S::subtitleLanguage);
  }
  Choices scores;
  for (int i = 10; i >= 1; --i) scores.push_back({std::to_string(i), std::to_string(i)});
  filter("MinCommunityRating", &S::scoreAtLeast, Mode::One, std::move(scores));
  if (fileFilters) {
    filter("Is3D", &S::threeD, Mode::Toggle);
    filter("HasSubtitles", &S::hasSubtitles, Mode::Toggle);
  }
  filter("Tags", &S::tags);
  if (shows)
    filter("SeriesStatus", &S::seriesStatus, Mode::One,
           {{"Continuing", {}, &S::continuing}, {"Ended", {}, &S::ended}});
  if (movies && supported.streamTypes) {
    filter("ExtendedVideoTypes", &S::dynamicRange);
    filter("VideoCodecs", &S::videoCodec);
    filter("AudioCodecs", &S::audioCodec);
    filter("SubtitleCodecs", &S::subtitleCodec);
  }
  if (movies && supported.collections) filter("CollectionIds", &S::collections, Mode::One);
}

const MovieTvFilter* find(const MovieTvPage& page, const std::string& id) {
  for (const auto& field : page.filters)
    if (field.id == id) return &field;
  return nullptr;
}

char separator(const std::string& field) {
  return field == "Genres" || field == "Tags" || field == "OfficialRatings" ? '|' : ',';
}

bool valid(const MovieTvFilter& field, const std::string& value) {
  if (field.mode == Mode::Toggle) return value == "1";
  if (!field.choices.empty())
    return std::any_of(field.choices.begin(), field.choices.end(), [&](const auto& c) { return c.id == value; });
  if (field.id == "Years" || field.id == "decade")
    return value.size() == 4 && value.front() != '0' && value.find_first_not_of("0123456789") == value.npos &&
           (field.id == "Years" || value.back() == '0');
  if (field.id == "StudioIds" || field.id == "CollectionIds" || field.id == "ExtendedVideoTypes") return key(value);
  return !value.empty() && value.find(separator(field.id)) == value.npos && value.find('\0') == value.npos;
}

void append(std::string& list, const std::string& value, char split = ',') {
  if (!list.empty()) list += split;
  list += value;
}

// There is just one Years parameter. Expand decades, then intersect
// with any selected years so the two filter rows still mean AND.
std::string years(const MovieTvQuery& query) {
  const auto decade = query.filters.find("decade");
  const auto year = query.filters.find("Years");
  std::string result;
  if (year != query.filters.end()) {
    for (const auto& y : year->second) {
      if (decade == query.filters.end() ||
          std::find(decade->second.begin(), decade->second.end(), y.substr(0, 3) + "0") != decade->second.end())
        append(result, y);
    }
  } else if (decade != query.filters.end()) {
    for (const auto& d : decade->second)
      for (char digit = '0'; digit <= '9'; ++digit) append(result, d.substr(0, 3) + digit);
  }
  return result;
}

bool filterPath(std::string& path, const MovieTvPage& page, const MovieTvQuery& query, const Filters& supported) {
  std::string flags;
  for (const auto& [name, selected] : query.filters) {
    const auto* field = find(page, name);
    if (!field || selected.empty() || (field->mode != Mode::Many && selected.size() != 1)) return false;
    for (const auto& value : selected)
      if (!valid(*field, value)) return false;
    if (name == "Years" || name == "decade") continue;
    const auto& first = selected.front();
    if (name == "watch") append(flags, first);
    else if (name == "favorites") append(flags, "IsFavorite");
    else if (name == "resolution") {
      if (first == "4K") path += "&Is4K=true";
      else path += first == "HD" ? supported.hd : supported.sd;
    } else if (field->mode == Mode::Toggle) {
      path += "&" + name + "=true";
    } else {
      std::string list;
      for (const auto& value : selected) append(list, value, separator(name));
      const auto escaped = encode(list);
      if (escaped.empty()) return false;
      path += "&" + name + "=" + escaped;
    }
  }
  if (!flags.empty()) path += "&Filters=" + flags;
  if (query.filters.count("Years") || query.filters.count("decade")) {
    const auto selected = years(query);
    if (selected.empty()) path.clear();
    else path += "&Years=" + selected;
  }
  return true;
}

void addChoices(Choices& choices, std::set<std::string>& seen, const MovieTvFilter& field, const json& values) {
  for (const auto& entry : values) {
    std::string name = entry.is_string() ? entry.get<std::string>() : text(entry, "Name");
    if (entry.is_number_integer()) name = entry.dump();
    std::string value = name;
    if (field.id == "decade" && name.size() == 4) {
      value = name.substr(0, 3) + "0";
      name = value + "–" + name.substr(0, 3) + "9";
    } else if ((field.id == "AudioLanguages" || field.id == "SubtitleLanguages") && entry.contains("Value")) {
      value = text(entry, "Value");
    } else if (field.id == "StudioIds" || field.id == "ExtendedVideoTypes" || field.id == "CollectionIds") {
      value = text(entry, "Id");
    }
    if (!name.empty() && valid(field, value) && seen.insert(value).second)
      choices.push_back({std::move(value), std::move(name)});
  }
}

struct ChoiceList {
  std::string path;
  std::string member = "Items";
  bool paged = true;
};

ChoiceList choiceList(const Api& api, const std::string& user, Library type, const std::string& id,
                      const std::string& filter) {
  const auto field = filter == "decade" ? "Years" : filter;
  const auto params = scope(type, id);
  if (api.filters.groupedLists) {
    if (field == "StudioIds") return {"/Studios?" + params};
    const bool dated = field == "Years" || field == "OfficialRatings";
    return {(dated ? "/Items/Filters?" : "/Items/Filters2?") + params, field, false};
  }
  if (field == "CollectionIds")
    return {api.paths(user).items + "?Recursive=true&IncludeItemTypes=BoxSet&SortBy=SortName&ParentId=" + id};
  const auto query = "?UserId=" + user + "&Recursive=true&" + params;
  // Stream lists return all distinct values, ignoring StartIndex and Limit.
  if (field == "AudioLanguages" || field == "SubtitleLanguages") {
    const auto stream = field == "AudioLanguages" ? "Audio" : "Subtitle";
    return {"/StreamLanguages" + query + "&StreamType=" + stream, "Items", false};
  }
  if (field == "VideoCodecs" || field == "AudioCodecs" || field == "SubtitleCodecs" || field == "ExtendedVideoTypes")
    return {"/" + field + query, "Items", false};
  return {"/" + (field == "StudioIds" ? "Studios" : field) + query};
}

}  // namespace

MovieTvResult<std::string> libraryPath(const Api& api, const Paths& paths, Library type,
                                       const MovieTvQuery& query, MovieTvPage& page) {
  options(api.filters, type, page);
  const auto& sort = query.sort.empty() ? page.sorts.front().id : query.sort;
  const auto field = std::find_if(page.sorts.begin(), page.sorts.end(), [&](const auto& f) { return f.id == sort; });
  if (field == page.sorts.end()) return MovieTvError{Reason::InvalidAddress};
  std::string path = paths.items + "?Recursive=true&Fields=" + api.fields;
  path += "&" + scope(type, query.id) + "&SortBy=" + sort;
  if (!field->random) {
    if (!field->alphabetic) path += ",SortName";
    path += query.descending ? "&SortOrder=Descending" : "&SortOrder=Ascending";
    if (!field->alphabetic) path += ",Ascending";
  }
  // Collections have their own grid. Without this override even a filtered
  // library can contain BoxSet rows instead of individual titles.
  if (type == Library::Movies || type == Library::Shows) path += api.groupOverride;
  if (!filterPath(path, page, query, api.filters)) return MovieTvError{Reason::InvalidAddress};
  return path;
}

MovieTvResult<std::vector<MovieTvChoice>> Client::choices(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome& home,
    const MovieTvQuery& query, const std::string& filter, Cancel cancel) const {
  const auto* lib = library(home, query.id);
  if (!lib || lib->type == Library::Folders || lib->type == Library::Mixed ||
      query.source != MovieTvQuery::Source::Library)
    return MovieTvError{Reason::InvalidAddress};
  MovieTvPage controls;
  options(api.filters, lib->type, controls);
  const auto* field = find(controls, filter);
  if (!field || field->mode == Mode::Toggle) return MovieTvError{Reason::InvalidAddress};
  if (!field->choices.empty()) return field->choices;

  const auto list = choiceList(api, server.credentials.userId, lib->type, query.id, filter);
  Choices result;
  std::set<std::string> seen;
  int offset = 0;
  for (;;) {
    constexpr int size = 256;
    const auto params = list.paged ? "&StartIndex=" + std::to_string(offset) + "&Limit=" + std::to_string(size) : "";
    auto reply = api.request(server, origin, list.path + params, cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& data = std::get<json>(reply);
    const auto values = data.find(list.member);
    if (values == data.end() || !values->is_array()) return MovieTvError{Reason::InvalidReply};
    addChoices(result, seen, *field, *values);
    if (!list.paged) break;
    const auto total = window(api, data, offset, size);
    if (!total) return MovieTvError{Reason::InvalidReply};
    offset += int(values->size());
    if (offset >= *total) break;
  }
  return result;
}

}  // namespace mediabrowser
