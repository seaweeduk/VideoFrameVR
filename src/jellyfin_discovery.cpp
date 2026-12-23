#include "jellyfin_client.h"

#include "jellyfin_login.h"
#include "movietv_udp.h"

namespace {

std::optional<MovieTvClient::Found> discoveryReply(std::string_view packet, const char*) {
  const auto reply = server_json::json::parse(packet.begin(), packet.end(), nullptr, false);
  const auto id = server_json::text(reply, "Id");
  const auto name = jellyfin::serverName(reply, "Name");
  const auto base = server_json::text(reply, "Address");
  if (name.empty() || !jellyfin::identifier(id) || server_http::host(base).empty()) return {};
  return MovieTvClient::Found{base, id, name};
}

}  // namespace

MovieTvResult<std::vector<MovieTvClient::Found>> JellyfinClient::discover(Cancel cancel) const {
  return discoverMovieTvUdp(cancel, "who is JellyfinServer?", 7359, discoveryReply);
}
