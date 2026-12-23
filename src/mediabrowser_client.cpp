// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"
#include "whats_new.h"

#include <algorithm>

namespace mediabrowser {
namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using server_json::json;
using server_json::text;

bool versionNumber(const std::string& version) {
  if (version.empty() || version.size() > 128) return false;
  const auto build = version.substr(0, version.find('-'));
  const auto dots = std::count(build.begin(), build.end(), '.');
  return (dots == 2 || dots == 3) && build.front() != '.' && build.back() != '.' &&
         build.find("..") == build.npos && build.find_first_not_of("0123456789.") == build.npos;
}

}  // namespace

bool identifier(const std::string& id) {
  return !id.empty() && id.size() <= 256 &&
         id.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_") == id.npos;
}

std::string serverName(const json& data, const char* field) {
  auto name = text(data, field);
  if (name.size() > 256 || name.find_first_not_of(' ') == name.npos ||
      std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; })) return {};
  return name;
}

std::optional<Error> identify(const Http& request, MovieTvServer& server, MovieTvBrowse::Cancel cancel,
                              const char* minimum, bool (*accepts)(const json&)) {
  auto reply = request.anonymous(server, "/System/Info/Public", cancel);
  if (const auto* error = std::get_if<Error>(&reply)) {
    // A refusal on the public endpoint says nothing about the saved login.
    if (error->reason == Reason::Refused) return Error{Reason::Unreachable};
    return *error;
  }
  const auto& info = std::get<json>(reply);
  const auto id = text(info, "Id");
  const auto version = text(info, "Version");
  if (!identifier(id) || !versionNumber(version)) return Error{Reason::InvalidReply};
  if (!server.machineId.empty() && id != server.machineId) return Error{Reason::WrongServer};
  if (compareVersions(version, minimum) < 0) return Error{Reason::TooOld, minimum};
  if (!accepts(info)) return Error{Reason::InvalidReply};
  server.machineId = id;
  server.name = serverName(info, "ServerName");
  if (server.name.empty()) server.name = server_http::host(server.typed);
  return {};
}

MovieTvService service(std::string id, std::string name) {
  MovieTvService s{std::move(id), std::move(name)};
  auto& a = s.abilities;
  a.addressPassword = a.discovery = true;
  a.watched = a.favorites = true;
  a.collections = a.playlists = true;
  a.streamQuality = a.segments = a.seekImages = true;
  a.downloads = true;
  a.requiresEmbeddedDownloadTracks = true;
  a.completion = MovieTvAbilities::Completion::WatchedAtZero;
  return s;
}

}  // namespace mediabrowser
