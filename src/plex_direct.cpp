// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_direct.h"

#include "location.h"
#include "plex_client.h"
#include "plex_home.h"
#include "plex_request.h"
#include "stream_policy.h"

#include <glib.h>

#include <utility>

namespace plex {
namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using server_json::array;
using server_json::json;
using server_json::text;

// Plex sends numeric ids in the title and strings in the decision.
std::string field(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it != row.end() && it->is_number_integer()) return it->dump();
  return text(row, key);
}

// The server can return only the chosen version but all its parts. Match
// each by id, even when the chosen part isn't first in the reply.
const json* selected(const json& rows, const std::string& id) {
  const json* match = nullptr;
  for (const auto& row : rows) {
    const bool wanted = field(row, "id") == id;
    const auto flag = row.find("selected");
    if (flag != row.end() && *flag != wanted) return nullptr;
    if (!wanted) continue;
    if (match) return nullptr;
    match = &row;
  }
  return match;
}

std::optional<Error> checkDecision(const json& reply, const MovieTvFile& file, const std::string& partId) {
  const auto& decision = server_json::member(reply, "MediaContainer");
  for (const auto* key : {"generalDecisionCode", "mdeDecisionCode", "directPlayDecisionCode"}) {
    if (!decision.contains(key)) continue;
    const auto code = field(decision, key);
    if (code.size() != 4 || code.front() == '0' || code.find_first_not_of("0123456789") != code.npos)
      return Error{Reason::InvalidReply};
    if (code != "1000") return Error{Reason::NoDirectPlay};
  }
  const auto& items = array(decision, "Metadata");
  if (items.size() != 1 || field(items.front(), "ratingKey") != file.item) return Error{Reason::InvalidReply};
  const auto& media = array(items.front(), "Media");
  const auto* version = selected(media, file.version);
  if (!version) return Error{Reason::InvalidReply};
  const auto& parts = array(*version, "Part");
  const auto* part = selected(parts, partId);
  if (!part) return Error{Reason::InvalidReply};
  if (part->contains("decision")) {
    const auto value = text(*part, "decision");
    if (value.empty()) return Error{Reason::InvalidReply};
    if (value != "directplay") return Error{Reason::NoDirectPlay};
  } else if (!decision.contains("directPlayDecisionCode") || media.size() != 1 || parts.size() != 1) {
    // A container-wide success alone cannot identify one of several files.
    return Error{Reason::InvalidReply};
  }
  return {};
}

}  // namespace

std::optional<Error> direct(const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvFile& file,
                            size_t version, size_t part, const std::string& partId, MovieTvBrowse::Cancel cancel) {
  // The decision session is transient. Keep the file headers stable so
  // another open of the same original can share the current registration.
  auto* uuid = g_uuid_string_random();
  const std::string session(uuid);
  g_free(uuid);
  const auto path = "/video/:/transcode/universal/decision?path=%2Flibrary%2Fmetadata%2F" + file.item +
                    "&mediaIndex=" + std::to_string(version) + "&partIndex=" + std::to_string(part) +
                    "&directPlay=1&hasMDE=1&subtitles=none&protocol=http&location=" + location(origin) +
                    "&session=" + session;
  auto reply = request(server, origin, path, cancel, "Generic",
                       {"X-Plex-Client-Profile-Name: Generic", "X-Plex-Session-Identifier: " + session});
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  return checkDecision(std::get<json>(reply), file, partId);
}

MovieTvResult<MovieTvFile> original(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvTitle& title, size_t version, size_t part) {
  auto at = authorizedOrigin(server, origin, "Generic", "*/*");
  if (!at) return Error{Reason::InvalidAddress};
  if (version >= title.versions.size()) return Error{Reason::InvalidReply};
  const auto& media = title.versions[version];
  if (part >= media.parts.size()) return Error{Reason::InvalidReply};
  const auto& source = media.parts[part];
  if (!validId(title.item.id) || !validId(media.id) || !validId(source.id) ||
      movieTvLocator(server.id, title.item.id, media.id, source.name).empty())
    return Error{Reason::InvalidReply};

  return MovieTvFile{server.id, title.item.id, media.id, source.name, std::move(*at),
                     "/library/parts/" + source.id + "/file", server.unverifiedHost};
}

bool downloadPath(const std::string& part, const std::string& path) {
  if (!validId(part)) return false;
  const auto prefix = "/library/parts/" + part + "/";
  if (path.compare(0, prefix.size(), prefix)) return false;
  const auto end = path.find_first_not_of("0123456789", prefix.size());
  if (end == path.npos || end == prefix.size() || end - prefix.size() > 20 ||
      path.compare(end, 6, "/file.")) return false;
  const auto ext = path.substr(end + 6);
  return !ext.empty() && ext.size() <= 16 && ext.find_first_not_of(
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") == ext.npos;
}

MovieTvResult<MovieTvFile> downloadFile(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const MovieTvTitle& title, const std::string& version, const Decodes& decodes) {
  using Type = MovieTvItem::Type;
  if (origin.route == MovieTvRoute::Relay || (server.shared && !server.credentials.plexAccount))
    return Error{Reason::PlaybackDenied};
  if (title.item.type != Type::Movie && title.item.type != Type::Video && title.item.type != Type::Episode)
    return Error{Reason::NoVersions};
  size_t index = title.versions.size();
  for (size_t i = 0; i < title.versions.size(); ++i) {
    if (title.versions[i].id != version) continue;
    if (index != title.versions.size()) return Error{Reason::NoVersions};
    index = i;
  }
  if (index == title.versions.size()) return Error{Reason::NoVersions};
  const auto& media = title.versions[index];
  if (media.parts.size() > 1) return Error{Reason::MultipleParts};
  if (media.parts.empty()) return Error{Reason::NoVersions};
  const auto& part = media.parts.front();
  if (!downloadPath(part.id, part.downloadRef) || !part.bytes || part.bytes > INT64_MAX)
    return Error{Reason::NoVersions};
  for (const auto& other : title.versions)
    for (const auto& p : other.parts)
      if (&p != &part && p.id == part.id) return Error{Reason::NoVersions};

  auto planned = planDownload(media, decodes, plexClient().service().abilities);
  if (auto* error = std::get_if<Error>(&planned)) return *error;
  auto file = original(server, origin, title, index, 0);
  if (auto* result = std::get_if<MovieTvFile>(&file)) result->path = part.downloadRef + "?download=1";
  return file;
}

}  // namespace plex
