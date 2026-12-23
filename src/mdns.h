// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// IPv4 multicast DNS, as much as finding services on the home network takes
// (RFC 6762, 6763): asking for a service type's records and reading what
// answers. No daemon is needed or used. SMB discovery and Relay share it.
namespace mdns {

inline constexpr const char* kGroup = "224.0.0.251";
inline constexpr int kPort = 5353;

// A non-blocking UDP socket for multicast (IPv4, TTL 255); -1 if none.
int multicastSocket();
// The same, bound to mDNS's port and joined to its group on every interface
// that multicasts, so that it hears answers meant for anyone and the
// announcements a service makes by itself. Shares the port with a daemon
// that has it. -1 if it can't.
int listeningSocket();
// `packet` to `group`:`port` from each IPv4 interface that is up,
// multicasts and isn't the loopback.
void sendToEach(int fd, const char* group, int port, const std::string& packet);

enum Type : unsigned { A = 1, PTR = 12, TXT = 16, SRV = 33 };
// A query for `name`'s records of `type` (an mDNS query: id 0).
std::string question(std::string_view name, Type type);

// One record of a response, of class IN.
struct Record {
  std::string owner;  // lower case
  unsigned type = 0;
  std::string name;   // PTR: the name it points to, as sent; SRV: the target, lower case
  int port = 0;       // SRV
  std::string address;             // A, dotted
  std::vector<std::string> texts;  // TXT's strings
  bool goodbye = false;  // zero TTL: the service was withdrawn
};
// The answer, authority and additional records of a response, in order, up
// to the first that is broken; none if `packet` isn't a response.
std::vector<Record> records(const std::string& packet);

}  // namespace mdns
