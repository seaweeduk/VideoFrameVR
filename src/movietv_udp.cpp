// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_udp.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <tuple>

namespace {

bool ask(int fd, MovieTvBrowse::Cancel cancel, std::string_view question, uint16_t port, const char* multicast) {
  const int on = 1;
  const bool broadcast = setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) == 0;
  in_addr group{};
  const int ttl = 1;
  const bool haveGroup = multicast && inet_pton(AF_INET, multicast, &group) == 1 &&
                         setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) == 0;
  ifaddrs* interfaces = nullptr;
  if (getifaddrs(&interfaces) != 0) return false;
  bool sent = false;
  auto send = [&](in_addr address) {
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    dest.sin_addr = address;
    if (sendto(fd, question.data(), question.size(), 0, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) >= 0)
      sent = true;
  };
  for (auto* it = interfaces; it && !cancel; it = it->ifa_next) {
    if (!(it->ifa_flags & IFF_UP) || (it->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) ||
        !it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
    if (haveGroup && (it->ifa_flags & IFF_MULTICAST)) {
      const auto local = reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr;
      if (setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &local, sizeof(local)) == 0) send(group);
    }
    if (broadcast && (it->ifa_flags & IFF_BROADCAST) &&
        it->ifa_broadaddr && it->ifa_broadaddr->sa_family == AF_INET) {
      const auto address = reinterpret_cast<sockaddr_in*>(it->ifa_broadaddr)->sin_addr;
      if (address.s_addr != INADDR_ANY && address.s_addr != INADDR_BROADCAST) send(address);
    }
  }
  freeifaddrs(interfaces);
  return sent;
}

}  // namespace

std::vector<MovieTvClient::Found> discoverMovieTvUdp(MovieTvBrowse::Cancel cancel,
                                                    std::string_view question, uint16_t port,
                                                    MovieTvUdpReply parse, const char* multicast) {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  if (cancel) return {};
  const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (fd < 0) return {};
  struct Closer {
    int fd;
    ~Closer() { close(fd); }
  } closer{fd};
  const auto deadline = Clock::now() + 1500ms;
  if (!ask(fd, cancel, question, port, multicast)) return {};

  std::vector<MovieTvClient::Found> choices;
  pollfd descriptor{fd, POLLIN, 0};
  int packets = 0;
  while (!cancel && packets < 128 && choices.size() < 32) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    if (left <= 0ms) break;
    const auto ready = poll(&descriptor, 1, static_cast<int>(std::min(left, 50ms).count()));
    if (ready < 0 && errno == EINTR) continue;
    if (ready < 0 || (ready && !(descriptor.revents & POLLIN))) break;
    if (!ready) continue;
    if (cancel || Clock::now() >= deadline) break;
    char data[4096], sender[INET_ADDRSTRLEN];
    sockaddr_in from{};
    socklen_t length = sizeof(from);
    const auto size = recvfrom(fd, data, sizeof(data), MSG_TRUNC, reinterpret_cast<sockaddr*>(&from), &length);
    ++packets;
    if (size <= 0 || size > static_cast<ssize_t>(sizeof(data)) ||
        length != sizeof(from) || from.sin_family != AF_INET ||
        !inet_ntop(AF_INET, &from.sin_addr, sender, sizeof(sender))) continue;
    auto found = parse({data, static_cast<size_t>(size)}, sender);
    if (!found) continue;
    const auto same = [&](const auto& choice) { return choice.machineId == found->machineId; };
    if (std::none_of(choices.begin(), choices.end(), same)) choices.push_back(std::move(*found));
  }
  if (cancel) return {};
  std::sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) {
    return std::tie(a.name, a.base, a.machineId) < std::tie(b.name, b.base, b.machineId);
  });
  return choices;
}
