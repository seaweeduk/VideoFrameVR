// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"
#include "emby_login.h"
#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_login.h"
#include "location.h"
#include "stream_policy.h"

namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using namespace server_json;

// Refresh conversion choices and return the separate download grant.
// Recheck the viewer before each transfer or reuse.
MovieTvResult<bool> viewerPolicy(MovieTvServer& server, const MovieTvOrigin& origin,
                                 MovieTvBrowse::Cancel cancel) {
  if (auto error = jellyfin::identify(server, cancel)) return *error;
  auto me = jellyfin::request(server, origin, "/Users/Me", cancel);
  if (const auto* error = std::get_if<Error>(&me)) return *error;
  const auto& user = std::get<json>(me);
  if (text(user, "ServerId") != server.machineId) return Error{Reason::WrongServer};
  if (text(user, "Id") != server.credentials.userId) return Error{Reason::Refused};
  if (auto name = text(user, "Name"); validMovieTvLoginName(name)) server.loginName = std::move(name);
  const auto& policy = member(user, "Policy");
  const bool playback = flag(policy, "EnableMediaPlayback");
  if (playback && flag(policy, "EnableVideoPlaybackTranscoding")) server.presets.reset();
  else server.presets.emplace();
  return playback && flag(policy, "EnableContentDownloading");
}

// Viewers can read the library options. Only an explicit empty list rules
// out every provider; one episode without an intro tells us nothing.
bool noSegmentProviders(const MovieTvServer& server, const MovieTvOrigin& origin, MovieTvBrowse::Cancel cancel) {
  auto reply = jellyfin::previewBytes(server, origin, "/Libraries/AvailableOptions", cancel, 800);
  const auto* bytes = std::get_if<std::string>(&reply);
  if (!bytes || bytes->empty()) return false;
  const auto options = json::parse(*bytes, nullptr, false);
  const auto providers = options.find("MediaSegmentProviders");
  return providers != options.end() && providers->is_array() && providers->empty();
}

}  // namespace

MovieTvResult<MovieTvClient::Ready> JellyfinClient::connect(MovieTvServer server, Cancel cancel) const {
  const auto at = jellyfin::directOrigin(server);
  if (server.service != service().id || !at || !jellyfin::authorizedOrigin(server, *at))
    return Error{Reason::InvalidAddress};
  auto grant = viewerPolicy(server, *at, cancel);
  if (const auto* error = std::get_if<Error>(&grant)) return *error;
  auto shelves = home(server, *at, cancel);
  if (const auto* error = std::get_if<Error>(&shelves)) return *error;
  Ready ready{std::move(server), *at, std::get<MovieTvHome>(std::move(shelves)), {}};
  ready.origin.noSegmentProviders = noSegmentProviders(ready.server, ready.origin, cancel);
  if (std::get<bool>(grant)) ready.downloadSections.push_back(ready.server.machineId);
  return ready;
}

namespace {

MovieTvResult<MovieTvFile> original(const mediabrowser::Http& http,
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title,
    const std::string& version, const Decodes& decodes, const MovieTvAbilities& abilities,
    MovieTvBrowse::Cancel cancel) {
  if (cancel || !server.enabled) return Error{Reason::Unreachable};
  auto at = http.authorizedOrigin(server, origin);
  if (!at) return Error{Reason::InvalidAddress};
  const auto* media = title.version(version);
  if (!media || !mediabrowser::key(version) || media->parts.empty() ||
      (title.playItems.empty() && title.versions.size() != 1)) return Error{Reason::NoVersions};
  if (media->parts.size() != 1) return Error{Reason::MultipleParts};
  const auto* selected = title.playItem(*media);
  const auto& part = media->parts.front();
  if (!selected || !mediabrowser::key(selected->id) || part.id != selected->id || part.sourceId != version ||
      !part.bytes || part.bytes > INT64_MAX || movieTvLocator(server.id, part.id, version, part.name).empty())
    return Error{Reason::NoVersions};
  if (!selected->playbackAllowed || selected->section != server.machineId || part.downloadRef != part.id)
    return Error{Reason::PlaybackDenied};

  auto planned = planDownload(*media, decodes, abilities);
  if (const auto* error = std::get_if<Error>(&planned)) return *error;

  return MovieTvFile{server.id, selected->id, version, part.name, std::move(*at),
                     "/Items/" + selected->id + "/Download", server.unverifiedHost};
}

}  // namespace

MovieTvResult<MovieTvFile> JellyfinClient::download(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title,
    const std::string& version, const Decodes& decodes, Cancel cancel) const {
  if (server.service != service().id) return Error{Reason::InvalidAddress};
  auto file = original(jellyfin::request, server, origin, title, version, decodes, service().abilities, cancel);
  if (auto* error = std::get_if<Error>(&file)) return *error;
  if (std::get<MovieTvFile>(file).item != version) return Error{Reason::NoVersions};
  auto checked = server;
  auto grant = viewerPolicy(checked, origin, cancel);
  if (const auto* error = std::get_if<Error>(&grant)) return *error;
  if (!std::get<bool>(grant)) return Error{Reason::PlaybackDenied};
  return file;
}

MovieTvResult<MovieTvFile> EmbyClient::download(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title,
    const std::string& version, const Decodes& decodes, Cancel cancel) const {
  if (server.service != service().id) return Error{Reason::InvalidAddress};
  auto file = original(emby::request, server, origin, title, version, decodes, service().abilities, cancel);
  if (auto* error = std::get_if<Error>(&file)) return *error;
  auto checked = server;
  if (auto error = emby::identify(checked, cancel)) return *error;
  auto reply = emby::viewerPolicy(checked, origin, cancel);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& policy = std::get<json>(reply);
  if (!flag(policy, "EnableMediaPlayback") || !flag(policy, "EnableContentDownloading"))
    return Error{Reason::PlaybackDenied};
  // Without this parameter Emby can return the group's first file even
  // when the path names the correct item.
  std::get<MovieTvFile>(file).path += "?MediaSourceId=" + version;
  return file;
}
