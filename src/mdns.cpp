// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mdns.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>

namespace mdns {

namespace {

std::string lower(std::string text) {
  for (char& c : text) c = std::tolower(static_cast<unsigned char>(c));
  return text;
}

unsigned word(const std::string& packet, size_t pos) {
  return (static_cast<unsigned char>(packet[pos]) << 8) |
      static_cast<unsigned char>(packet[pos + 1]);
}

bool dnsName(const std::string& packet, size_t& pos, std::string& name) {
  size_t at = pos;
  bool jumped = false;
  name.clear();
  for (size_t steps = 0; steps < packet.size(); ++steps) {
    if (at >= packet.size()) return false;
    const unsigned len = static_cast<unsigned char>(packet[at++]);
    if ((len & 192) == 192) {
      if (at >= packet.size()) return false;
      const size_t target = ((len & 63) << 8) | static_cast<unsigned char>(packet[at++]);
      if (!jumped) pos = at;
      jumped = true;
      at = target;
    } else {
      if (len > 63 || at + len > packet.size()) return false;
      if (!jumped) pos = at + len;
      if (!len) return true;
      if (!name.empty()) name += '.';
      name.append(packet, at, len);
      if (name.size() > 255) return false;
      at += len;
    }
  }
  return false;
}

}  // namespace

int multicastSocket() {
  const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd >= 0) {
    const int ttl = 255;
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
  }
  return fd;
}

int listeningSocket() {
  const int fd = multicastSocket();
  if (fd < 0) return -1;
  const int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
  sockaddr_in any{};
  any.sin_family = AF_INET;
  any.sin_port = htons(kPort);
  any.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(fd, reinterpret_cast<const sockaddr*>(&any), sizeof any) != 0) {
    close(fd);
    return -1;
  }
  ifaddrs* interfaces = nullptr;
  bool joined = false;
  if (getifaddrs(&interfaces) == 0) {
    for (auto* it = interfaces; it; it = it->ifa_next) {
      if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_UP) ||
          !(it->ifa_flags & IFF_MULTICAST) || (it->ifa_flags & IFF_LOOPBACK))
        continue;
      ip_mreqn join{};
      inet_pton(AF_INET, kGroup, &join.imr_multiaddr);
      join.imr_address = reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr;
      join.imr_ifindex = static_cast<int>(if_nametoindex(it->ifa_name));
      if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &join, sizeof join) == 0) joined = true;
    }
    freeifaddrs(interfaces);
  }
  if (!joined) {
    close(fd);
    return -1;
  }
  return fd;
}

void sendToEach(int fd, const char* group, int port, const std::string& packet) {
  sockaddr_in dest{};
  dest.sin_family = AF_INET;
  dest.sin_port = htons(port);
  inet_pton(AF_INET, group, &dest.sin_addr);
  ifaddrs* interfaces = nullptr;
  if (getifaddrs(&interfaces) != 0) return;
  for (auto* it = interfaces; it; it = it->ifa_next) {
    if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET ||
        !(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_MULTICAST) ||
        (it->ifa_flags & IFF_LOOPBACK)) continue;
    const auto addr = reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr;
    if (setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &addr, sizeof(addr)) == 0)
      sendto(fd, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
  }
  freeifaddrs(interfaces);
}

std::string question(std::string_view name, Type type) {
  std::string q("\0\0\0\0\0\1\0\0\0\0\0\0", 12);
  for (size_t at = 0; at < name.size();) {
    const size_t dot = std::min(name.find('.', at), name.size());
    q += static_cast<char>(dot - at);
    q.append(name.substr(at, dot - at));
    at = dot + 1;
  }
  q += '\0';
  q += static_cast<char>(type >> 8);
  q += static_cast<char>(type & 255);
  q += std::string("\0\1", 2);  // class IN
  return q;
}

std::vector<Record> records(const std::string& packet) {
  std::vector<Record> out;
  if (packet.size() < 12 || !(word(packet, 2) & 0x8000)) return out;
  size_t pos = 12;
  std::string owner, value;
  for (unsigned i = 0; i < word(packet, 4); ++i) {
    if (!dnsName(packet, pos, owner) || pos + 4 > packet.size()) return out;
    pos += 4;
  }
  const unsigned count = word(packet, 6) + word(packet, 8) + word(packet, 10);
  for (unsigned i = 0; i < count; ++i) {
    if (!dnsName(packet, pos, owner) || pos + 10 > packet.size()) return out;
    const unsigned type = word(packet, pos), cls = word(packet, pos + 2) & 0x7fff;
    const size_t end = pos + 10 + word(packet, pos + 8);
    const bool goodbye = !word(packet, pos + 4) && !word(packet, pos + 6);
    pos += 10;
    if (end > packet.size()) return out;
    Record r;
    r.goodbye = goodbye;
    r.owner = lower(owner);
    r.type = type;
    bool read = false;
    if (cls == 1 && type == PTR) {
      read = dnsName(packet, pos, r.name) && pos <= end;
    } else if (cls == 1 && type == SRV && pos + 6 <= end) {
      r.port = static_cast<int>(word(packet, pos + 4));
      pos += 6;
      read = dnsName(packet, pos, value) && pos <= end;
      r.name = lower(value);
    } else if (cls == 1 && type == A && end - pos == 4) {
      char ip[INET_ADDRSTRLEN];
      inet_ntop(AF_INET, packet.data() + pos, ip, sizeof(ip));
      r.address = ip;
      read = true;
    } else if (cls == 1 && type == TXT) {
      read = true;
      for (size_t at = pos; at < end;) {
        const size_t len = static_cast<unsigned char>(packet[at++]);
        if (at + len > end) {
          read = false;
          break;
        }
        r.texts.emplace_back(packet, at, len);
        at += len;
      }
    }
    if (read) out.push_back(std::move(r));
    pos = end;
  }
  return out;
}

}  // namespace mdns
