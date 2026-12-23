// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"

#include "emby_items.h"
#include "emby_login.h"
#include "emby_media.h"
#include "mediabrowser_browse.h"

namespace emby {

using server_json::json;
using server_json::text;
using Reason = MovieTvError::Reason;

const mediabrowser::Http request{[](const MovieTvCredentials& c) {
  std::string header = "X-Emby-Authorization: Emby ";
  if (!c.userId.empty()) header += "UserId=\"" + c.userId + "\", ";
  std::vector<std::string> headers{header + mediabrowser::deviceFields(c.deviceId)};
  if (!c.token.empty()) headers.push_back("X-Emby-Token: " + c.token);
  return headers;
}};

std::optional<MovieTvError> identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel) {
  // Other servers can also answer the public route under /emby.
  return mediabrowser::identify(request, server, cancel, "4.10.3.0", [](const json& info) {
    return !info.contains("StartupWizardCompleted");
  });
}

MovieTvResult<json> viewerPolicy(const MovieTvServer& server, const MovieTvOrigin& origin,
                                 MovieTvBrowse::Cancel cancel, std::string* loginName) {
  auto reply = request(server, origin, "/Users/" + server.credentials.userId, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& user = std::get<json>(reply);
  if (text(user, "ServerId") != server.machineId) return MovieTvError{Reason::WrongServer};
  if (text(user, "Id") != server.credentials.userId) return MovieTvError{Reason::Refused};
  const auto& policy = server_json::member(user, "Policy");
  if (!policy.contains("EnableMediaPlayback") || !policy["EnableMediaPlayback"].is_boolean())
    return MovieTvError{Reason::InvalidReply};
  if (loginName) {
    auto name = text(user, "Name");
    if (validMovieTvLoginName(name)) *loginName = std::move(name);
  }
  return policy;
}

MovieTvResult<MovieTvItem> item(const json& row) {
  return mediabrowser::item(row, !server_json::flag(row, "Disabled"));
}

static mediabrowser::Paths paths(const std::string& user) {
  const auto root = "/Users/" + user;
  const auto next = "/Shows/NextUp?UserId=" + user;
  return {root + "/Views", root + "/Items/Resume?MediaTypes=Video", next, next, root + "/Items",
          "/Persons?UserId=" + user + "&", "?UserId=" + user + "&Fields=SortName,ProductionYear",
          root + "/PlayedItems/", root + "/FavoriteItems/"};
}

static const auto protocol = [] {
  mediabrowser::Api api{request, "who is EmbyServer?", "/emby", identify, paths, item, media,
                        "&GroupItemsIntoCollections=false"};
  api.fields = "SortName,ProductionYear";
  api.filters.streamTypes = api.filters.collections = api.filters.resolutionSort = true;
  api.filters.hd = "&IsHD=true&Is4K=false";
  api.filters.sd = "&IsHD=false";
  api.canDelete = canDelete;
  return api;
}();

}  // namespace emby

EmbyClient::EmbyClient() : Client(emby::protocol) {}

const MovieTvService& EmbyClient::service() const {
  static const auto descriptor = [] {
    auto s = mediabrowser::service("emby", "Emby");
    s.abilities.versionEdits = true;
    s.abilities.deletion = true;
    return s;
  }();
  return descriptor;
}

MovieTvResult<MovieTvClient::Ready> EmbyClient::connect(MovieTvServer server, Cancel cancel) const {
  using Reason = MovieTvError::Reason;
  using server_json::flag;
  const auto at = emby::directOrigin(server);
  if (server.service != service().id || !at || !emby::authorizedOrigin(server, *at))
    return MovieTvError{Reason::InvalidAddress};
  if (auto error = emby::identify(server, cancel)) return *error;
  auto grant = emby::viewerPolicy(server, *at, cancel, &server.loginName);
  if (auto* error = std::get_if<MovieTvError>(&grant)) return *error;
  const auto& policy = std::get<server_json::json>(grant);
  server.playbackAllowed = flag(policy, "EnableMediaPlayback");
  if (server.playbackAllowed && flag(policy, "EnableVideoPlaybackTranscoding")) server.presets.reset();
  else server.presets.emplace();
  auto shelves = home(server, *at, cancel);
  if (auto* error = std::get_if<MovieTvError>(&shelves)) return *error;
  Ready ready{std::move(server), *at, std::get<MovieTvHome>(std::move(shelves)), {}};
  if (ready.server.playbackAllowed && flag(policy, "EnableContentDownloading"))
    ready.downloadSections.push_back(ready.server.machineId);
  return ready;
}

const MovieTvClient& embyClient() {
  static const EmbyClient client;
  return client;
}
