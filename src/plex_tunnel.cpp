// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_tunnel.h"

#include "movietv_client.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace plex {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr int kLinks = 8;
constexpr size_t kHeader = 4096;
constexpr int kSocket = SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC;

struct Endpoint {
  sockaddr_storage address{};
  socklen_t length = 0;
  std::string authority;
};

// authorizedOrigin has already checked the exact base, route and advertised
// IP together. Accept only the canonical HTTPS authority we can reproduce.
bool endpoint(const MovieTvOrigin& origin, Endpoint& to) {
  if (origin.route == MovieTvRoute::Relay || origin.resolveIp.find('\0') != std::string::npos) return false;
  const auto parts = server_http::baseOrigin(origin.base);
  const auto& host = parts.host;
  constexpr std::string_view suffix = ".plex.direct";
  if (host.size() <= suffix.size() || host.size() > 253 ||
      host.compare(host.size() - suffix.size(), suffix.size(), suffix) ||
      host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != host.npos) return false;
  to.authority = host + ":" + parts.port;
  if (origin.base != "https://" + to.authority) return false;
  uint16_t port = 0;
  const auto end = parts.port.data() + parts.port.size();
  const auto parsed = std::from_chars(parts.port.data(), end, port);
  if (parsed.ec != std::errc() || parsed.ptr != end || !port) return false;
  // The native reader can bypass even an explicit per-file proxy. Don't
  // guess how it interprets an exclusion list, or edit the environment.
  for (const char* name : {"no_proxy", "NO_PROXY"})
    if (const char* excluded = std::getenv(name); excluded && *excluded) return false;
  sockaddr_in v4{};
  sockaddr_in6 v6{};
  if (inet_pton(AF_INET, origin.resolveIp.c_str(), &v4.sin_addr) == 1) {
    v4.sin_family = AF_INET;
    v4.sin_port = htons(port);
    to.length = sizeof(v4);
    std::memcpy(&to.address, &v4, sizeof(v4));
  } else if (inet_pton(AF_INET6, origin.resolveIp.c_str(), &v6.sin6_addr) == 1) {
    v6.sin6_family = AF_INET6;
    v6.sin6_port = htons(port);
    to.length = sizeof(v6);
    std::memcpy(&to.address, &v6, sizeof(v6));
  } else {
    return false;
  }
  return true;
}

struct Buffer {
  char bytes[32768];
  size_t begin = 0, end = 0;

  bool empty() const { return begin == end; }
  bool read(int fd, size_t limit = sizeof(bytes)) {
    const auto n = recv(fd, bytes + end, limit - end, 0);
    if (n < 0) return errno == EAGAIN || errno == EINTR;
    if (!n) return false;
    end += n;
    return true;
  }
  bool write(int fd) {
    const auto n = send(fd, bytes + begin, end - begin, MSG_NOSIGNAL);
    if (n < 0) return errno == EAGAIN || errno == EINTR;
    begin += n;
    if (empty()) begin = end = 0;
    return n > 0;
  }
};

struct Link {
  enum class Stage { Request, Connecting, Forward };
  Stage stage = Stage::Request;
  Clock::time_point until = Clock::now() + 5s;
  int client, server = -1;
  Buffer up, down;

  explicit Link(int fd) : client(fd) {}
  ~Link() {
    close(client);
    if (server >= 0) close(server);
  }

  void watch(pollfd& local, pollfd& remote) const {
    short a = 0, b = 0;
    if (stage == Stage::Request) a = POLLIN;
    if (stage == Stage::Connecting) b = POLLOUT;
    if (stage == Stage::Forward) {
      // Apply backpressure independently in each direction.
      if (up.empty()) a |= POLLIN;
      else b |= POLLOUT;
      if (down.empty()) b |= POLLIN;
      else a |= POLLOUT;
    }
    local = {a ? client : -1, a, 0};
    remote = {b ? server : -1, b, 0};
  }

  bool request(const Endpoint& to) {
    if (!up.read(client, kHeader)) return false;
    const std::string_view header(up.bytes, up.end);
    const auto end = header.find("\r\n\r\n");
    if (end == header.npos) return up.end < kHeader;
    const auto line = header.substr(0, header.find("\r\n"));
    if (end + 4 != up.end || (line != "CONNECT " + to.authority + " HTTP/1.1" &&
                             line != "CONNECT " + to.authority + " HTTP/1.0")) return false;
    up.end = 0;
    server = socket(to.address.ss_family, kSocket, 0);
    if (server < 0) return false;
    if (connect(server, reinterpret_cast<const sockaddr*>(&to.address), to.length) &&
        errno != EINPROGRESS) return false;
    stage = Stage::Connecting;
    until = Clock::now() + 5s;
    return true;
  }

  bool advance(const Endpoint& to, short local, short remote) {
    if (Clock::now() >= until) return false;
    if (!(local | remote)) return true;
    if ((local | remote) & (POLLERR | POLLNVAL)) return false;
    if (stage == Stage::Request) return request(to);
    if (stage == Stage::Connecting) {
      int error = 0;
      socklen_t n = sizeof(error);
      if (!(remote & POLLOUT) || getsockopt(server, SOL_SOCKET, SO_ERROR, &error, &n) || error) return false;
      constexpr char reply[] = "HTTP/1.1 200 Connection established\r\n\r\n";
      down.end = sizeof(reply) - 1;
      std::memcpy(down.bytes, reply, down.end);
      stage = Stage::Forward;
    } else {
      if ((local & POLLOUT) && !down.write(client)) return false;
      if ((remote & POLLOUT) && !up.write(server)) return false;
      if ((local & POLLIN) && !up.read(client)) return false;
      if ((remote & POLLIN) && !down.read(server)) return false;
      if (((local & POLLHUP) && !(local & POLLIN)) || ((remote & POLLHUP) && !(remote & POLLIN))) return false;
    }
    until = Clock::now() + 30s;
    return true;
  }
};

void serve(int listener, int wake, const Endpoint& to) {
  std::array<std::optional<Link>, kLinks> links;
  for (;;) {
    pollfd fds[2 + 2 * kLinks]{{wake, POLLIN, 0}, {listener, POLLIN, 0}};
    int timeout = -1;
    for (int i = 0; i < kLinks; ++i) {
      auto& local = fds[2 + 2 * i];
      auto& remote = fds[3 + 2 * i];
      if (links[i]) {
        links[i]->watch(local, remote);
        timeout = 500;
      } else local.fd = remote.fd = -1;
    }
    if (poll(fds, std::size(fds), timeout) < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (fds[0].revents || (fds[1].revents & ~POLLIN)) break;
    std::optional<Link>* slot = nullptr;
    for (int i = 0; i < kLinks; ++i) {
      auto& link = links[i];
      if (link && !link->advance(to, fds[2 + 2 * i].revents, fds[3 + 2 * i].revents)) link.reset();
      if (!link) slot = &link;
    }
    if (fds[1].revents) {
      const int fd = accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
      if (fd < 0) {
        if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) continue;
        break;
      }
      if (slot) slot->emplace(fd);
      else close(fd);
    }
  }
  close(listener);
}

}  // namespace

std::shared_ptr<Tunnel> Tunnel::open(const MovieTvOrigin& origin) {
  Endpoint to;
  if (!endpoint(origin, to)) return {};
  std::shared_ptr<Tunnel> tunnel(new Tunnel);
  tunnel->wake_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (tunnel->wake_ < 0) return {};
  const int listener = socket(AF_INET, kSocket, 0);
  if (listener < 0) return {};
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t n = sizeof(local);
  auto* address = reinterpret_cast<sockaddr*>(&local);
  if (bind(listener, address, n) || getsockname(listener, address, &n) || listen(listener, kLinks)) {
    close(listener);
    return {};
  }
  tunnel->port_ = ntohs(local.sin_port);
  try {
    tunnel->worker_ = std::thread(serve, listener, tunnel->wake_, std::move(to));
  } catch (const std::system_error&) {
    close(listener);
    return {};
  }
  return tunnel;
}

void Tunnel::cancel() {
  while (eventfd_write(wake_, 1) && errno == EINTR) {}
}

void Tunnel::finish() {
  if (worker_.joinable()) {
    cancel();
    worker_.join();
  }
}

Tunnel::~Tunnel() {
  finish();  // also covers abandoned setup on the negotiation worker
  if (wake_ >= 0) close(wake_);
}

}  // namespace plex
