// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

#include <string_view>

// Broadcast on each local network, optionally also multicast. The parser
// sees one complete datagram and its numeric IPv4 sender.
using MovieTvUdpReply = std::optional<MovieTvClient::Found> (*)(std::string_view packet, const char* sender);
std::vector<MovieTvClient::Found> discoverMovieTvUdp(MovieTvBrowse::Cancel cancel,
                                                    std::string_view question, uint16_t port,
                                                    MovieTvUdpReply parse, const char* multicast = nullptr);
