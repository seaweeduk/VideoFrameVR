// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"
#include "emby_items.h"
#include "emby_request.h"
#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_request.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <set>

namespace {
using Reason = MovieTvError::Reason;
using server_json::json;

std::string playedDate(int64_t ms) {
  if (ms <= 0) return {};
  const std::time_t seconds = ms / 1000;
  std::tm utc{};
  if (!gmtime_r(&seconds, &utc) || utc.tm_year > 9999 - 1900) return {};
  char date[25];
  if (std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &utc) != 19) return {};
  std::snprintf(date + 19, sizeof(date) - 19, ".%03uZ", unsigned(ms % 1000));
  return date;
}

bool valid(const MovieTvServer& server, const MovieTvPlay& play, const MovieTvEdit& edit) {
  return !server.id.empty() && play.server == server.id && mediabrowser::key(play.item) &&
         edit.durationMs > 0 && edit.durationMs <= mediabrowser::kMaxFileSeconds * 1000 &&
         edit.positionMs >= 0 && edit.positionMs <= edit.durationMs &&
         (!edit.finished || edit.positionMs == edit.durationMs);
}

std::string detailPath(const MovieTvServer& server, const std::string& id) {
  return "/Users/" + emby::encode(server.credentials.userId) + "/Items/" + id;
}

// A grouped detail can still exist after the selected file has been replaced.
// Check both directions before trusting a copy's bookmark or writing UserData.
bool matchesCopy(const MovieTvServer& server, const json& row, const std::string& item, std::string_view version) {
  if (row.contains("ServerId") && server_json::text(row, "ServerId") != server.machineId) return false;
  if (row.contains("PartCount") && (!row["PartCount"].is_number_integer() || row["PartCount"] != 1)) return false;
  const auto& files = server_json::array(row, "MediaSources");
  if (files.size() > MovieTvProgress::kMaxSiblings + 1) return false;
  std::set<std::string> items, sources;
  bool found = false;
  for (const auto& file : files) {
    const auto id = server_json::text(file, "ItemId");
    const auto source = server_json::text(file, "Id");
    if (!emby::key(id) || !emby::key(source) || !items.insert(id).second || !sources.insert(source).second)
      return false;
    if (id == item && source == version) found = true;
  }
  return found;
}

// PlayedItems can erase another cut's bookmark. UserData is per cut,
// but omitting Played or PlayCount resets it even on a simple rewind.
std::optional<MovieTvError> writeCut(const MovieTvServer& server, const MovieTvOrigin& origin,
                                     const std::string& item, const json& row, std::optional<bool> watched,
                                     int64_t positionMs, int64_t changedMs, MovieTvBrowse::Cancel cancel) {
  const auto mark = emby::fileBookmark(row, item);
  if (!mark || !mark->playCount) return MovieTvError{Reason::InvalidReply};
  json body{{"Played", watched.value_or(mark->watched)}, {"PlayCount", *mark->playCount},
            {"PlaybackPositionTicks", positionMs * 10000}};
  auto date = playedDate(changedMs);
  if (date.empty()) date = server_json::text(server_json::member(row, "UserData"), "LastPlayedDate");
  if (!date.empty()) body["LastPlayedDate"] = date;
  const auto path = detailPath(server, item) + "/UserData";
  auto saved = emby::request(server, origin, path, cancel, emby::Method::Post, body);
  if (auto* error = std::get_if<MovieTvError>(&saved)) return *error;
  return {};
}
}  // namespace

MovieTvClient::BookmarkReader JellyfinClient::bookmarkReader() const {
  return [](const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& id,
            std::string_view, Cancel cancel) -> MovieTvResult<MovieTvBookmark> {
    if (!jellyfin::key(id)) return MovieTvError{Reason::InvalidAddress};
    // The grid and even a combined ID query can hide an alternate cut.
    auto reply = jellyfin::request(server, origin, "/Items?ids=" + id + "&limit=1&videoTypes=VideoFile", cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& rows = server_json::array(std::get<json>(reply), "Items");
    if (rows.size() != 1) return MovieTvError{Reason::InvalidReply};
    if (auto mark = jellyfin::fileBookmark(rows.front(), id)) return *mark;
    return MovieTvError{Reason::InvalidReply};
  };
}

std::optional<MovieTvError> JellyfinClient::saveProgress(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                        const MovieTvPlay& play, const MovieTvEdit& edit,
                                                        Cancel cancel) const {
  // A pending edit can outlive its copy. The selected item alone identifies the cut.
  if (!valid(server, play, edit) || (!play.version.empty() && play.version != play.item))
    return MovieTvError{Reason::InvalidAddress};
  if (edit.finished)
    return change(server, origin, {play.item, MovieTvChange::Watched{true}}, cancel);

  json body{{"PlaybackPositionTicks", edit.positionMs * 10000}};
  // A grouped rewatch may stay hidden without its original play date.
  if (edit.positionMs > 0) {
    const auto date = playedDate(edit.changedMs);
    if (!date.empty()) body["LastPlayedDate"] = date;
  }
  auto reply = jellyfin::request(server, origin, "/UserItems/" + play.item + "/UserData",
                                 cancel, jellyfin::Method::Post, body);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  if (server_json::text(std::get<json>(reply), "ItemId") != play.item) return MovieTvError{Reason::InvalidReply};
  return {};
}

MovieTvClient::BookmarkReader EmbyClient::bookmarkReader() const {
  return [](const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& id,
            std::string_view copyVersion, Cancel cancel) -> MovieTvResult<MovieTvBookmark> {
    if (!emby::key(id)) return MovieTvError{Reason::InvalidAddress};
    // Even a list filtered to one id can return a stale play count.
    const auto method = copyVersion.empty() ? emby::Method::Get : emby::Method::Title;
    auto reply = emby::request(server, origin, detailPath(server, id), cancel, method);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    const auto& row = std::get<json>(reply);
    if (!copyVersion.empty() && !matchesCopy(server, row, id, copyVersion)) return MovieTvError{Reason::InvalidReply};
    if (auto mark = emby::fileBookmark(row, id)) return *mark;
    return MovieTvError{Reason::InvalidReply};
  };
}

std::optional<MovieTvError> EmbyClient::change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const MovieTvChange& change, Cancel cancel) const {
  const auto* watched = std::get_if<MovieTvChange::Watched>(&change.value);
  if (!watched) return Client::change(server, origin, change, cancel);
  if (!emby::key(change.item)) return MovieTvError{Reason::InvalidAddress};
  auto reply = emby::request(server, origin, detailPath(server, change.item), cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& row = std::get<json>(reply);
  if (server_json::text(row, "Id") != change.item) return MovieTvError{Reason::InvalidReply};
  // Keep whole-show edits and ordinary single-file history on the server's
  // standard route. A version picker targets just one of the grouped items.
  if (server_json::text(row, "Type") == "Series") return Client::change(server, origin, change, cancel);
  const auto& files = server_json::array(row, "MediaSources");
  if (std::none_of(files.begin(), files.end(), [&](const auto& file) {
        return server_json::text(file, "ItemId") == change.item;
      })) return MovieTvError{Reason::InvalidReply};
  if (files.size() == 1) return Client::change(server, origin, change, cancel);
  return writeCut(server, origin, change.item, row, watched->value, 0, 0, cancel);
}

std::optional<MovieTvError> EmbyClient::saveProgress(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                    const MovieTvPlay& play, const MovieTvEdit& edit,
                                                    Cancel cancel) const {
  const bool copy = !edit.version.empty();
  if (!valid(server, play, edit) || (copy && edit.version != play.version))
    return MovieTvError{Reason::InvalidAddress};
  const auto path = detailPath(server, play.item);
  auto reply = emby::request(server, origin, path, cancel, copy ? emby::Method::Title : emby::Method::Get);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& row = std::get<json>(reply);
  if (copy) {
    if (!matchesCopy(server, row, play.item, edit.version)) return MovieTvError{Reason::InvalidReply};
  } else if (!play.version.empty()) {
    const auto& files = server_json::array(row, "MediaSources");
    if (std::none_of(files.begin(), files.end(), [&](const json& file) {
          return server_json::text(file, "ItemId") == play.item && server_json::text(file, "Id") == play.version;
        })) return MovieTvError{Reason::NoVersions};
  }
  return writeCut(server, origin, play.item, row, edit.finished ? std::optional<bool>{true} : std::nullopt,
                  edit.finished ? 0 : edit.positionMs,
                  edit.positionMs > 0 ? edit.changedMs : 0, cancel);
}
