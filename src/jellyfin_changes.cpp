#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_request.h"

#include <cmath>

std::optional<MovieTvError> JellyfinClient::change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                   const MovieTvChange& change, Cancel cancel) const {
  using namespace jellyfin;
  using Reason = MovieTvError::Reason;
  if (!key(change.item)) return MovieTvError{Reason::InvalidAddress};
  Method method = Method::Post;
  std::string path;
  std::optional<server_json::json> body;
  if (const auto* rating = std::get_if<MovieTvChange::Rating>(&change.value)) {
    const auto value = rating->stars * 2;
    if (value < 0 || value > 10 || std::floor(value) != value)
      return MovieTvError{Reason::InvalidAddress};
    path = "/UserItems/" + change.item;
    if (value == 0) {
      // Posting zero stores zero and null leaves the old score in place.
      path += "/Rating";
      method = Method::Delete;
    } else {
      path += "/UserData";
      body = server_json::json{{"Rating", int(value)}};
    }
  } else if (const auto* watched = std::get_if<MovieTvChange::Watched>(&change.value)) {
    path = "/UserPlayedItems/" + change.item;
    if (!watched->value) method = Method::Delete;
  } else {
    path = "/UserFavoriteItems/" + change.item;
    if (!std::get<MovieTvChange::Favorite>(change.value).value) method = Method::Delete;
  }
  auto reply = request(server, origin, path, cancel, method, body);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  if (server_json::text(std::get<server_json::json>(reply), "ItemId") != change.item)
    return MovieTvError{Reason::InvalidReply};
  return {};
}
