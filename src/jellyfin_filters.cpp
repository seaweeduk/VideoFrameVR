#include "jellyfin_browse.h"

#include "jellyfin_client.h"
#include "jellyfin_items.h"
#include "jellyfin_request.h"
#include "strings.h"

#include <algorithm>
#include <set>

namespace jellyfin {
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

void options(Library type, MovieTvPage& page) {
  const bool movies = type == Library::Movies;
  const bool shows = type == Library::Shows;
  auto sort = [&](const char* id, MovieTvLabel label, bool descending = true) {
    page.sorts.push_back({id, {}, descending, label == &S::sortTitle, label == &S::random, label});
  };
  sort("SortName", &S::sortTitle, false);
  if (movies || shows) sort("PremiereDate", &S::releaseDate);
  sort("DateCreated", &S::dateAdded);
  if (shows) sort("DateLastContentAdded", &S::latestEpisode);
  if (movies) sort("DatePlayed", &S::dateWatched);
  sort("Runtime", &S::runtime);
  if (movies) sort("CriticRating", &S::critics);
  if (movies || shows) {
    sort("CommunityRating", &S::audience);
    sort("OfficialRating", &S::ageRating, false);
  }
  if (movies) sort("PlayCount", &S::mostPlayed);
  sort("Random", &S::random, false);

  auto filter = [&](const char* id, MovieTvLabel label, Mode mode = Mode::Many, Choices choices = {}) {
    page.filters.push_back({id, {}, mode, label, std::move(choices)});
  };
  filter("watch", &S::watchStatus, Mode::One, {{"IsUnplayed", {}, &S::notWatched},
                                               {"IsResumable", {}, &S::inProgress},
                                               {"IsPlayed", {}, &S::watched}});
  filter("favorites", &S::favorites, Mode::Toggle);
  if (type == Library::Videos) {
    filter("Is4K", &S::fourK, Mode::Toggle);
    return;
  }
  filter("Genres", &S::genre);
  filter("Years", &S::year);
  filter("decade", &S::decade);
  filter("OfficialRatings", &S::ageRating);
  filter("resolution", &S::resolution, Mode::One,
         {{"SD", {}, &S::sd}, {"HD", {}, &S::hd}, {"4K", {}, &S::fourK}});
  filter("StudioIds", &S::studio);
  filter("AudioLanguages", &S::soundLanguage);
  filter("SubtitleLanguages", &S::subtitleLanguage);
  Choices scores;
  for (int i = 10; i >= 1; --i) scores.push_back({std::to_string(i), std::to_string(i)});
  filter("MinCommunityRating", &S::scoreAtLeast, Mode::One, std::move(scores));
  filter("Is3D", &S::threeD, Mode::Toggle);
  filter("HasSubtitles", &S::hasSubtitles, Mode::Toggle);
  filter("Tags", &S::tags);
  if (shows)
    filter("SeriesStatus", &S::seriesStatus, Mode::One,
           {{"Continuing", {}, &S::continuing}, {"Ended", {}, &S::ended}});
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
  if (field.id == "StudioIds") return key(value);
  return !value.empty() && value.find(separator(field.id)) == value.npos && value.find('\0') == value.npos;
}

void append(std::string& list, const std::string& value, char split = ',') {
  if (!list.empty()) list += split;
  list += value;
}

// Jellyfin has just one Years parameter. Expand decades, then intersect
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

bool filterPath(std::string& path, const MovieTvPage& page, const MovieTvQuery& query) {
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
      else path += first == "HD" ? "&IsHd=true" : "&IsHd=false";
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

void addChoices(Choices& choices, const MovieTvFilter& field, const json& values) {
  std::set<std::string> seen;
  for (const auto& entry : values) {
    std::string name = entry.is_string() ? entry.get<std::string>() : text(entry, "Name");
    if (entry.is_number_integer()) name = entry.dump();
    std::string value = name;
    if (field.id == "decade" && name.size() == 4) {
      value = name.substr(0, 3) + "0";
      name = value + "–" + name.substr(0, 3) + "9";
    } else if (field.id == "AudioLanguages" || field.id == "SubtitleLanguages") {
      value = text(entry, "Value");
    } else if (field.id == "StudioIds") {
      value = text(entry, "Id");
    }
    if (!name.empty() && valid(field, value) && seen.insert(value).second)
      choices.push_back({std::move(value), std::move(name)});
  }
}

}  // namespace

MovieTvResult<std::string> libraryPath(Library type, const MovieTvQuery& query, MovieTvPage& page) {
  options(type, page);
  const auto& sort = query.sort.empty() ? page.sorts.front().id : query.sort;
  const auto field = std::find_if(page.sorts.begin(), page.sorts.end(), [&](const auto& f) { return f.id == sort; });
  if (field == page.sorts.end()) return MovieTvError{Reason::InvalidAddress};
  auto path = "/Items?Recursive=true&Fields=SortName&" + scope(type, query.id) + "&SortBy=" + sort;
  if (!field->random) {
    if (!field->alphabetic) path += ",SortName";
    path += query.descending ? "&SortOrder=Descending" : "&SortOrder=Ascending";
    if (!field->alphabetic) path += ",Ascending";
  }
  // Collections have their own grid. Without this override even a filtered
  // library can contain BoxSet rows instead of individual titles.
  if (type == Library::Movies || type == Library::Shows) path += "&CollapseBoxSetItems=false";
  if (!filterPath(path, page, query)) return MovieTvError{Reason::InvalidAddress};
  return path;
}

}  // namespace jellyfin

MovieTvResult<std::vector<MovieTvChoice>> JellyfinClient::choices(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome& home,
    const MovieTvQuery& query, const std::string& filter, Cancel cancel) const {
  using namespace jellyfin;
  const auto* lib = library(home, query.id);
  if (!lib || lib->type == Library::Folders || lib->type == Library::Mixed ||
      query.source != MovieTvQuery::Source::Library)
    return MovieTvError{Reason::InvalidAddress};
  MovieTvPage controls;
  options(lib->type, controls);
  const auto* field = find(controls, filter);
  if (!field || field->mode == Mode::Toggle) return MovieTvError{Reason::InvalidAddress};
  if (!field->choices.empty()) return field->choices;

  const bool studios = filter == "StudioIds";
  const bool dated = filter == "Years" || filter == "decade" || filter == "OfficialRatings";
  const std::string route = studios ? "/Studios?" : dated ? "/Items/Filters?" : "/Items/Filters2?";
  const auto path = route + scope(lib->type, query.id);
  const auto member = studios ? "Items" : filter == "decade" ? "Years" : filter.c_str();
  Choices result;
  int offset = 0;
  for (;;) {
    constexpr int size = 256;
    const auto params = studios ? "&StartIndex=" + std::to_string(offset) + "&Limit=" + std::to_string(size) : "";
    auto reply = request(server, origin, path + params, cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& data = std::get<json>(reply);
    const auto values = data.find(member);
    if (values == data.end() || !values->is_array()) return MovieTvError{Reason::InvalidReply};
    addChoices(result, *field, *values);
    if (!studios) break;
    const auto total = window(data, offset, size);
    if (!total) return MovieTvError{Reason::InvalidReply};
    offset += int(values->size());
    if (offset >= *total) break;
  }
  return result;
}
