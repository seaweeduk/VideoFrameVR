// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"

#include "movietv_udp.h"

namespace mediabrowser {
namespace {

std::optional<MovieTvClient::Found> discoveryReply(std::string_view packet, const char*) {
  const auto reply = server_json::json::parse(packet.begin(), packet.end(), nullptr, false);
  const auto id = server_json::text(reply, "Id");
  const auto name = serverName(reply, "Name");
  const auto base = server_json::text(reply, "Address");
  if (name.empty() || !identifier(id) || server_http::host(base).empty()) return {};
  return MovieTvClient::Found{base, id, name};
}

}  // namespace

MovieTvResult<std::vector<MovieTvClient::Found>> Client::discover(Cancel cancel) const {
  return discoverMovieTvUdp(cancel, api.discovery, 7359, discoveryReply);
}

}  // namespace mediabrowser
