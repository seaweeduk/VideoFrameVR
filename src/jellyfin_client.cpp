#include "jellyfin_client.h"

#include "jellyfin_login.h"
#include "whats_new.h"

#include <algorithm>

namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using server_json::json;
using server_json::text;

constexpr char kMinimum[] = "12.4.0";

bool versionNumber(const std::string& version) {
  if (version.empty() || version.size() > 128) return false;
  const auto build = version.substr(0, version.find('-'));
  const auto dots = std::count(build.begin(), build.end(), '.');
  return (dots == 2 || dots == 3) && build.front() != '.' && build.back() != '.' &&
         build.find("..") == build.npos && build.find_first_not_of("0123456789.") == build.npos;
}

}  // namespace

bool jellyfin::identifier(const std::string& id) {
  return !id.empty() && id.size() <= 256 &&
         id.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_") == id.npos;
}

std::string jellyfin::serverName(const json& data, const char* field) {
  auto name = text(data, field);
  if (name.size() > 256 || name.find_first_not_of(' ') == name.npos ||
      std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; })) return {};
  return name;
}

std::optional<Error> jellyfin::identify(MovieTvServer& server, MovieTvBrowse::Cancel cancel) {
  auto reply = anonymous(server, "/System/Info/Public", cancel);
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
  if (compareVersions(version, kMinimum) < 0) return Error{Reason::TooOld, kMinimum};
  if (!server_json::flag(info, "StartupWizardCompleted")) return Error{Reason::InvalidReply};
  server.machineId = id;
  server.name = serverName(info, "ServerName");
  if (server.name.empty()) server.name = server_http::host(server.typed);
  return {};
}

const MovieTvService& JellyfinClient::service() const {
  static const MovieTvService descriptor = [] {
    MovieTvService s{"jellyfin", "Jellyfin"};
    auto& a = s.abilities;
    a.addressPassword = a.discovery = true;
    a.ratings = a.watched = a.favorites = true;
    a.collections = a.playlists = true;
    a.streamQuality = a.segments = a.seekImages = true;
    a.downloads = a.deletion = true;
    a.subtitles = MovieTvAbilities::Subtitles::Temporary;
    a.requiresEmbeddedDownloadTracks = true;
    a.completion = MovieTvAbilities::Completion::WatchedAtZero;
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
