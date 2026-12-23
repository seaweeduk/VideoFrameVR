// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"
#include "mediabrowser_items.h"

namespace mediabrowser {

std::optional<MovieTvError> Client::change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const MovieTvChange& change, Cancel cancel) const {
  using Reason = MovieTvError::Reason;
  if (!key(change.item)) return MovieTvError{Reason::InvalidAddress};
  const auto paths = api.paths(server.credentials.userId);
  const auto* watched = std::get_if<MovieTvChange::Watched>(&change.value);
  const auto* favorite = std::get_if<MovieTvChange::Favorite>(&change.value);
  if (!watched && !favorite) return MovieTvError{Reason::InvalidAddress};
  const bool value = watched ? watched->value : favorite->value;
  const auto path = (watched ? paths.watched : paths.favorite) + change.item;
  auto reply = api.request(server, origin, path, cancel, value ? Method::Post : Method::Delete);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& data = std::get<server_json::json>(reply);
  if (api.echoesItem || data.contains("ItemId")) {
    if (server_json::text(data, "ItemId") != change.item) return MovieTvError{Reason::InvalidReply};
  } else {
    const auto field = watched ? "Played" : "IsFavorite";
    if (!data.contains(field) || data[field] != value) return MovieTvError{Reason::InvalidReply};
  }
  return {};
}

}  // namespace mediabrowser
