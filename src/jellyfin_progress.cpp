#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_request.h"

#include <cstdio>
#include <ctime>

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
}  // namespace

MovieTvClient::BookmarkReader JellyfinClient::bookmarkReader() const {
  return [](const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& id,
            Cancel cancel) -> MovieTvResult<MovieTvBookmark> {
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
  if (server.id.empty() || play.server != server.id || !jellyfin::key(play.item) ||
      (!play.version.empty() && play.version != play.item) ||
      edit.durationMs <= 0 || edit.durationMs > jellyfin::kMaxFileSeconds * 1000 ||
      edit.positionMs < 0 || edit.positionMs > edit.durationMs ||
      (edit.finished && edit.positionMs != edit.durationMs)) return MovieTvError{Reason::InvalidAddress};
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
