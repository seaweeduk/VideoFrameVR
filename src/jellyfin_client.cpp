// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_login.h"
#include "jellyfin_media.h"
#include "mediabrowser_browse.h"

#include <cmath>

namespace jellyfin {

using server_json::json;
using server_json::text;

const mediabrowser::Http request{[](const MovieTvCredentials& c) {
  auto header = "Authorization: MediaBrowser " + mediabrowser::deviceFields(c.deviceId);
  if (!c.token.empty()) header += ", Token=\"" + c.token + "\"";
  return std::vector<std::string>{std::move(header)};
}};

std::optional<MovieTvError> identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel) {
  return mediabrowser::identify(request, server, cancel, "12.4.0", [](const json& info) {
    return server_json::flag(info, "StartupWizardCompleted");
  });
}

MovieTvResult<MovieTvItem> item(const json& row) {
  auto result = mediabrowser::item(row, text(row, "PlayAccess") == "Full");
  const auto rating = server_json::number<double>(server_json::member(row, "UserData"), "Rating");
  auto* card = std::get_if<MovieTvItem>(&result);
  if (card && rating >= 1 && rating <= 10 && std::floor(rating) == rating)
    card->userRating = float(rating / 2);
  return result;
}

std::optional<MovieTvBookmark> fileBookmark(const json& row, const std::string& id) {
  if (text(server_json::member(row, "UserData"), "ItemId") != id) return {};
  return mediabrowser::fileBookmark(row, id);
}

// A whole-show watched edit can leave the episode detail's bookmark stale.
// The exact-ID list has current user data, even straight after that edit.
static std::optional<MovieTvError> episodeState(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                json& detail, MovieTvBrowse::Cancel cancel) {
  const auto id = text(detail, "Id");
  auto reply = request(server, origin, "/Items?Ids=" + id + "&Limit=1", cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& rows = server_json::array(std::get<json>(reply), "Items");
  if (rows.size() != 1 || text(rows.front(), "Type") != "Episode" || !fileBookmark(rows.front(), id))
    return MovieTvError{MovieTvError::Reason::InvalidReply};
  detail["UserData"] = server_json::member(rows.front(), "UserData");
  return {};
}

static mediabrowser::Paths paths(const std::string&) {
  return {"/UserViews", "/UserItems/Resume?MediaTypes=Video", "/Shows/NextUp?EnableResumable=false",
          "/Shows/NextUp?EnableResumable=true", "/Items", "/Persons?", "?Fields=SortName",
          "/UserPlayedItems/", "/UserFavoriteItems/"};
}

static const auto protocol = [] {
  mediabrowser::Api api{request, "who is JellyfinServer?", "", identify, paths, item, media,
                        "&CollapseBoxSetItems=false"};
  api.seasonFilter = "&IsMissing=false";
  api.episodeFilter = "&IsMissing=false&ExcludeLocationTypes=Virtual";
  api.echoesOffset = api.echoesItem = api.videoPlaylists = true;
  api.folderViews = true;
  api.filters.groupedLists = api.filters.seriesFiles = api.filters.extendedOrder = true;
  api.quickConnect = quickConnect;
  api.episodeState = episodeState;
  api.canDelete = canDelete;
  return api;
}();

}  // namespace jellyfin

JellyfinClient::JellyfinClient() : Client(jellyfin::protocol) {}

std::optional<MovieTvError> JellyfinClient::change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                   const MovieTvChange& change, Cancel cancel) const {
  using Reason = MovieTvError::Reason;
  const auto* rating = std::get_if<MovieTvChange::Rating>(&change.value);
  if (!rating) return Client::change(server, origin, change, cancel);
  const auto value = rating->stars * 2;
  if (!jellyfin::key(change.item) || value < 0 || value > 10 || std::floor(value) != value)
    return MovieTvError{Reason::InvalidAddress};
  // Posting zero stores zero and null leaves the old score in place.
  const auto path = "/UserItems/" + change.item;
  auto reply = value == 0
      ? jellyfin::request(server, origin, path + "/Rating", cancel, jellyfin::Method::Delete)
      : jellyfin::request(server, origin, path + "/UserData", cancel, jellyfin::Method::Post,
                          server_json::json{{"Rating", int(value)}});
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  if (server_json::text(std::get<server_json::json>(reply), "ItemId") != change.item)
    return MovieTvError{Reason::InvalidReply};
  return {};
}

const MovieTvService& JellyfinClient::service() const {
  static const MovieTvService descriptor = [] {
    auto s = mediabrowser::service("jellyfin", "Jellyfin");
    s.abilities.ratings = true;
    s.abilities.quickConnect = true;
    s.abilities.deletion = true;
    s.abilities.subtitles = MovieTvAbilities::Subtitles::Temporary;
    return s;
  }();
  return descriptor;
}

StreamPresets JellyfinClient::presets(const MovieTvServer& server) const {
  if (server.presets && server.presets->empty()) return {};
  // Jellyfin Web's limits are total rates. The server chooses the picture size.
  StreamPresets result;
  for (int kbps : {120000, 80000, 60000, 40000, 20000, 15000, 10000, 8000, 6000, 4000, 3000, 1500, 720, 420})
    result.push_back(StreamQuality::preset(0, kbps));
  return result;
}

const MovieTvClient& jellyfinClient() {
  static const JellyfinClient client;
  return client;
}
