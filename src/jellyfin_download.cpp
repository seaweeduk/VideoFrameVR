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
  if (std::get<bool>(grant)) ready.downloadSections.push_back(ready.server.machineId);
  return ready;
}

MovieTvResult<MovieTvFile> JellyfinClient::download(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title,
    const std::string& version, const Decodes& decodes, Cancel cancel) const {
  if (cancel || !server.enabled) return Error{Reason::Unreachable};
  auto at = jellyfin::authorizedOrigin(server, origin);
  if (!at || server.service != service().id) return Error{Reason::InvalidAddress};
  const auto* media = title.version(version);
  if (!media || !jellyfin::key(version) || media->parts.empty() ||
      (title.playItems.empty() && title.versions.size() != 1)) return Error{Reason::NoVersions};
  if (media->parts.size() != 1) return Error{Reason::MultipleParts};
  const auto* selected = title.playItem(*media);
  const auto& part = media->parts.front();
  if (!selected || selected->id != version || part.id != version || part.sourceId != version ||
      !part.bytes || part.bytes > INT64_MAX || movieTvLocator(server.id, version, version, part.name).empty())
    return Error{Reason::NoVersions};
  if (!selected->playbackAllowed || selected->section != server.machineId || part.downloadRef != version)
    return Error{Reason::PlaybackDenied};

  auto planned = planDownload(*media, decodes, service().abilities);
  if (const auto* error = std::get_if<Error>(&planned)) return *error;

  auto checked = server;
  auto grant = viewerPolicy(checked, origin, cancel);
  if (const auto* error = std::get_if<Error>(&grant)) return *error;
  if (!std::get<bool>(grant)) return Error{Reason::PlaybackDenied};
  return MovieTvFile{server.id, selected->id, version, part.name, std::move(*at),
                     "/Items/" + selected->id + "/Download", server.unverifiedHost};
}
