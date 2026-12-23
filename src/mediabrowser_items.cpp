// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_items.h"

#include "mediabrowser_browse.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <string_view>

namespace mediabrowser {

bool key(const std::string& value) {
  return !value.empty() && value.size() <= 128 &&
         value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == value.npos;
}

namespace {

using namespace server_json;
using Type = MovieTvItem::Type;
using Reason = MovieTvError::Reason;

Type typeOf(const std::string& kind) {
  if (kind == "Movie") return Type::Movie;
  if (kind == "Video") return Type::Video;
  if (kind == "Series") return Type::Show;
  if (kind == "Season") return Type::Season;
  if (kind == "Episode") return Type::Episode;
  if (kind == "Person") return Type::Person;
  if (kind == "BoxSet") return Type::Collection;
  if (kind == "Playlist") return Type::Playlist;
  if (kind == "Folder" || kind == "CollectionFolder") return Type::Folder;
  return Type::Unsupported;
}

int index(const json& row, const char* field) {
  const auto n = number<double>(row, field);
  return n > 0 && n <= std::numeric_limits<int>::max() ? int(n) : 0;
}

double seconds(const json& row, const char* field) {
  const auto ticks = number<double>(row, field);
  return ticks > 0 && ticks <= std::numeric_limits<int64_t>::max() ? ticks / 10000000 : 0;
}

void userData(MovieTvItem& result, const json& data) {
  result.watched = flag(data, "Played");
  result.favorite = flag(data, "IsFavorite");
  result.position = seconds(data, "PlaybackPositionTicks");
  const auto count = data.find("PlayCount");
  if (count != data.end() && count->is_number_integer() && *count >= 0)
    result.playCount = count->get<uint64_t>();
}

std::string image(const std::string& id, const std::string& kind, const std::string& tag) {
  if (!key(id) || !key(tag)) return {};
  return "/" + id + "/" + kind + "/" + tag;
}

std::string firstTag(const json& row, const char* field) {
  const auto& tags = array(row, field);
  return !tags.empty() && tags.front().is_string() ? tags.front().get<std::string>() : std::string{};
}

void art(MovieTvItem& result, const json& row) {
  auto primary = text(member(row, "ImageTags"), "Primary");
  if (primary.empty()) primary = text(row, "PrimaryImageTag");
  const auto own = image(result.id, "Primary", primary);
  const auto series = image(result.showId, "Primary", text(row, "SeriesPrimaryImageTag"));
  result.poster = result.type == Type::Episode || own.empty() ? series : own;
  if (result.poster.empty())
    result.poster = image(text(row, "ParentPrimaryImageItemId"), "Primary", text(row, "ParentPrimaryImageTag"));
  if (result.poster.empty()) result.poster = own;
  if (result.type == Type::Episode) result.landscape = own;
  if (result.landscape.empty()) result.landscape = image(result.id, "Backdrop", firstTag(row, "BackdropImageTags"));
  if (result.landscape.empty())
    result.landscape = image(text(row, "ParentBackdropItemId"), "Backdrop", firstTag(row, "ParentBackdropImageTags"));
  if (result.landscape.empty()) result.landscape = image(result.id, "Thumb", text(member(row, "ImageTags"), "Thumb"));
  if (result.landscape.empty() && result.type == Type::Video) result.landscape = own;
}

}  // namespace

std::optional<MovieTvBookmark> fileBookmark(const json& row, const std::string& id) {
  const auto& data = member(row, "UserData");
  const auto ticks = data.find("PlaybackPositionTicks");
  const auto count = data.find("PlayCount");
  const auto played = data.find("Played");
  if (text(row, "Id") != id || (data.contains("ItemId") && text(data, "ItemId") != id) ||
      ticks == data.end() || !ticks->is_number_integer() ||
      count == data.end() || !count->is_number_integer() ||
      played == data.end() || !played->is_boolean()) return {};
  const auto position = ticks->get<uint64_t>();
  const auto plays = count->get<uint64_t>();
  if (position > kMaxFileSeconds * 10000000 || plays > std::numeric_limits<int32_t>::max()) return {};
  // Match the local millisecond checkpoint, but only a literal zero proves a reset.
  const int64_t ms = position ? std::max<uint64_t>(1, (position + 5000) / 10000) : 0;
  return MovieTvBookmark{ms, played->get<bool>(), plays, {}};
}

MovieTvResult<MovieTvItem> item(const json& row, bool allowed) {
  MovieTvItem result;
  result.id = text(row, "Id");
  result.title = text(row, "Name");
  const auto kind = text(row, "Type");
  if (!key(result.id) || result.title.empty() || kind.empty()) return MovieTvError{Reason::InvalidReply};
  result.type = typeOf(kind);
  result.sortTitle = text(row, "SortName");
  result.summary = text(row, "Overview");
  result.date = text(row, "PremiereDate").substr(0, 10);
  result.year = index(row, "ProductionYear");
  result.duration = seconds(row, "RunTimeTicks");
  result.playbackAllowed = result.type != Type::Unsupported && allowed;
  if (result.type == Type::Season || result.type == Type::Episode) {
    result.showId = text(row, "SeriesId");
    result.showTitle = text(row, "SeriesName");
    if (!key(result.showId)) return MovieTvError{Reason::InvalidReply};
    if (result.type == Type::Episode) {
      result.seasonId = text(row, "SeasonId");
      if (!key(result.seasonId)) return MovieTvError{Reason::InvalidReply};
      // Even a missing episode can have full play permission. Keep it out
      // of recommendations and search results that have no season filter.
      if (text(row, "LocationType") == "Virtual") {
        result.type = Type::Unsupported;
        result.playbackAllowed = false;
      }
      result.season = index(row, "ParentIndexNumber");
      result.episode = index(row, "IndexNumber");
    } else {
      result.season = index(row, "IndexNumber");
    }
  }
  userData(result, member(row, "UserData"));
  art(result, row);
  return result;
}

void credit(MovieTvItem& result, const json& person) {
  const auto type = text(person, "Type");
  if (type == "Director") result.director = true;
  if (type == "Writer") result.writer = true;
  if (type == "Actor" || type == "GuestStar") {
    result.cast = true;
    if (result.role.empty()) result.role = text(person, "Role");
  }
}

namespace {

void people(MovieTvTitle& title, const json& row) {
  std::map<std::string, size_t> positions;
  for (const auto& person : array(row, "People")) {
    auto id = text(person, "Id");
    auto name = text(person, "Name");
    if (!key(id) || name.empty()) continue;
    auto [it, added] = positions.emplace(id, title.people.size());
    if (added) {
      auto& p = title.people.emplace_back();
      p.type = Type::Person;
      p.id = std::move(id);
      p.title = std::move(name);
      art(p, person);
    }
    credit(title.people[it->second], person);
  }
}

void facts(MovieTvTitle& title, const json& row) {
  const auto& providers = member(row, "ProviderIds");
  title.imdb = text(providers, "Imdb");
  title.tmdb = text(providers, "Tmdb");
  title.tvdb = text(providers, "Tvdb");
  title.ageRating = text(row, "OfficialRating");
  const auto& studios = array(row, "Studios");
  if (!studios.empty()) title.studio = text(studios.front(), "Name");
  const auto critics = number<double>(row, "CriticRating", -1);
  if (critics >= 0 && critics <= 100) title.critics = critics / 10;
  const auto audience = number<double>(row, "CommunityRating", -1);
  if (audience >= 0 && audience <= 10) title.audience = audience;
  people(title, row);
  for (const auto* field : {"Genres", "Tags"}) {
    const bool tags = std::string_view(field) == "Tags";
    const auto& entries = array(row, field);
    const auto& values = tags && entries.empty() ? array(row, "TagItems") : entries;
    for (const auto& value : values) {
      const auto name = value.is_string() ? value.get<std::string>() : text(value, "Name");
      if (name.empty()) continue;
      if (!tags) title.genres.push_back(name);
      if (name.find('|') != name.npos) continue;
      auto& tag = title.tags.emplace_back();
      tag.type = Type::Tag;
      tag.tagKind = field;
      tag.title = tag.id = name;
    }
  }
}

std::optional<MovieTvError> nextEpisode(const Api& api, const MovieTvServer& server, const MovieTvOrigin& origin,
                                        MovieTvTitle& title, MovieTvBrowse::Cancel cancel) {
  const auto path = api.paths(server.credentials.userId).nextEpisode + "&Limit=1&SeriesId=" + title.item.id;
  auto reply = api.request(server, origin, path, cancel);
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (auto* error = std::get_if<MovieTvError>(&reply)) {
    if (error->reason == Reason::InvalidReply || error->reason == Reason::Unreachable) return {};
    return *error;
  }
  const auto& rows = array(std::get<json>(reply), "Items");
  if (rows.size() != 1) return {};
  auto parsed = api.item(rows.front());
  const auto* episode = std::get_if<MovieTvItem>(&parsed);
  // For a different physical series, let the show choose from its own page.
  if (episode && episode->type == Type::Episode && episode->showId == title.item.id)
    title.nextEpisode = *episode;
  return {};
}

}  // namespace

MovieTvResult<MovieTvTitle> Client::title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                          const MovieTvHome&, const std::string& id, Cancel cancel) const {
  if (!key(id)) return MovieTvError{Reason::InvalidAddress};
  auto reply = api.request(server, origin, api.paths(server.credentials.userId).items + "/" + id, cancel, Method::Title);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  auto& detail = std::get<json>(reply);
  if (text(detail, "Id") != id) return MovieTvError{Reason::InvalidReply};
  // Only the original viewer detail can grant deletion. A bookmark
  // refresh may replace UserData, and a group has no single target.
  const bool canDelete = api.canDelete && api.canDelete(server, detail);
  if (api.episodeState && text(detail, "Type") == "Episode")
    if (auto error = api.episodeState(server, origin, detail, cancel)) return *error;
  auto parsed = api.item(detail);
  if (auto* error = std::get_if<MovieTvError>(&parsed)) return *error;
  MovieTvTitle title;
  title.item = std::get<MovieTvItem>(std::move(parsed));
  facts(title, detail);
  if (title.item.type == Type::Show) {
    if (auto error = nextEpisode(api, server, origin, title, cancel)) return *error;
  } else if (title.item.type == Type::Movie || title.item.type == Type::Episode || title.item.type == Type::Video) {
    if (auto error = api.media(server, origin, detail, title, cancel)) return *error;
    if (canDelete && title.versions.size() == 1 && title.versions.front().parts.size() == 1)
      title.versions.front().canDelete = true;
  } else {
    return MovieTvError{Reason::InvalidReply};
  }
  if (!server.playbackAllowed) {
    title.item.playbackAllowed = false;
    if (title.nextEpisode) title.nextEpisode->playbackAllowed = false;
    for (auto& cut : title.playItems) cut.second.playbackAllowed = false;
  }
  return title;
}

MovieTvResult<std::string> Client::picture(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const std::string& ref, int width, int height, Cancel cancel) const {
  auto get = pictureWorker();
  if (!get) return MovieTvError{MovieTvError::Reason::Unreachable};
  return get(server, origin, ref, width, height, cancel);
}

MovieTvClient::PictureWorker Client::pictureWorker() const {
  auto* handle = curl_easy_init();
  if (!handle) return {};
  std::shared_ptr<CURL> curl(handle, curl_easy_cleanup);
  return [curl, request = api.request](const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& ref,
                                       int width, int height, Cancel cancel) -> MovieTvResult<std::string> {
    const auto start = ref.find('/', 1);
    const auto end = ref.rfind('/');
    if (start == ref.npos || start == end || ref.front() != '/' ||
        width <= 0 || height <= 0 || width > 4096 || height > 4096)
      return MovieTvError{Reason::InvalidAddress};
    const auto id = ref.substr(1, start - 1);
    const auto type = ref.substr(start + 1, end - start - 1);
    const auto tag = ref.substr(end + 1);
    if (!key(id) || !key(tag) || (type != "Primary" && type != "Backdrop" && type != "Thumb"))
      return MovieTvError{Reason::InvalidAddress};
    const auto path = "/Items/" + id + "/Images/" + type + "?tag=" + tag +
                      "&maxWidth=" + std::to_string(width) + "&maxHeight=" + std::to_string(height);
    return request.pictureBytes(curl.get(), server, origin, path, cancel);
  };
}

}  // namespace mediabrowser
