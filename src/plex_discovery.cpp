// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_discovery.h"

#include "movietv_udp.h"
#include "plex_connections.h"

#include <glib.h>

#include <charconv>
#include <map>

namespace plex {
namespace {

std::optional<MovieTvClient::Found> gdmReply(std::string_view packet, const char* sender) {
  constexpr std::string_view status = "HTTP/1.0 200 OK\r\n";
  if (packet.substr(0, status.size()) != status) return {};
  packet.remove_prefix(status.size());
  std::map<std::string, std::string> fields;
  while (packet != "\r\n") {
    const auto end = packet.find("\r\n");
    if (end == packet.npos) return {};
    const auto line = packet.substr(0, end);
    packet.remove_prefix(end + 2);
    const auto colon = line.find(':');
    if (!colon || colon == line.npos) return {};
    std::string key(line.substr(0, colon));
    for (auto& c : key) {
      constexpr std::string_view punctuation = "!#$%&'*+-.^_`|~";
      if (!g_ascii_isalnum(c) && punctuation.find(c) == punctuation.npos) return {};
      c = g_ascii_tolower(c);
    }
    auto value = line.substr(colon + 1);
    while (!value.empty() && value.front() == ' ') value.remove_prefix(1);
    auto text = parseMovieTvAlias(std::string(value));
    if (!text || !fields.emplace(key, std::move(*text)).second) return {};
  }

  const auto& id = fields["resource-identifier"];
  const auto& name = fields["name"];
  if (fields["content-type"] != "plex/media-server" || !identifier(id) || name.empty()) return {};
  const auto& value = fields["port"];
  uint16_t port = 0;
  const auto end = value.data() + value.size();
  const auto parsed = std::from_chars(value.data(), end, port);
  if (parsed.ec != std::errc() || parsed.ptr != end || !port) return {};

  // Display only. Never resolve Host or make a request to a GDM address.
  return MovieTvClient::Found{std::string("http://") + sender + ":" + std::to_string(port), id, name};
}

}  // namespace

std::vector<MovieTvClient::Found> discover(MovieTvBrowse::Cancel cancel) {
  return discoverMovieTvUdp(cancel, "M-SEARCH * HTTP/1.0", 32414, gdmReply, "239.0.0.250");
}

}  // namespace plex
