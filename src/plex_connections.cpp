// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_connections.h"

#include "plex_client.h"
#include "server_http.h"

#include <arpa/inet.h>
#include <glib.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

namespace plex {

bool identifier(const std::string& value) {
  constexpr auto allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
  return !value.empty() && value.size() <= 128 && value.find_first_not_of(allowed) == value.npos;
}

bool validToken(const std::string& value) {
  return !value.empty() && value.size() <= 4096 &&
         std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > ' ' && c < 127; });
}

std::string digest(const std::string& value) {
  auto* hex = g_compute_checksum_for_string(G_CHECKSUM_SHA256, value.c_str(), value.size());
  std::string result(hex);
  g_free(hex);
  return result;
}

namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using Route = MovieTvRoute;
using server_json::array;
using server_json::flag;
using server_json::json;
using server_json::text;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr size_t kMaxAddresses = 12;
constexpr std::string_view kViewerPrefix = "viewer:";

std::string trimmed(const std::string& s) {
  const auto start = s.find_first_not_of(" \r\n\t");
  return start == s.npos ? std::string() : s.substr(start, s.find_last_not_of(" \r\n\t") - start + 1);
}

std::string withoutRoot(std::string host) {
  if (!host.empty() && host.back() == '.') host.pop_back();
  return host;
}

bool subdomain(const std::string& host, std::string_view suffix) {
  return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

enum class Family { IPv4, Unknown, IPv6 };

Family numericFamily(const std::string& ip) {
  if (ip.find('\0') != ip.npos) return Family::Unknown;
  in_addr v4{};
  in6_addr v6{};
  if (inet_pton(AF_INET, ip.c_str(), &v4) == 1) return Family::IPv4;
  if (inet_pton(AF_INET6, ip.c_str(), &v6) == 1) return Family::IPv6;
  return Family::Unknown;
}

bool numeric(const std::string& ip) {
  return numericFamily(ip) != Family::Unknown;
}

// Bypassing a proxy (e.g. for a bare name) doesn't establish a LAN route.
Route typedRoute(const std::string& host) {
  const auto name = withoutRoot(host);
  if (name == "localhost" || subdomain(name, ".local")) return Route::Lan;
  in_addr v4{};
  if (inet_pton(AF_INET, name.c_str(), &v4) == 1) {
    const auto ip = ntohl(v4.s_addr);
    if ((ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == 0xac1 ||
        (ip >> 16) == 0xc0a8 || (ip >> 16) == 0xa9fe)
      return Route::Lan;
  }
  in6_addr v6{};
  if (inet_pton(AF_INET6, name.c_str(), &v6) == 1 &&
      (IN6_IS_ADDR_LOOPBACK(&v6) || IN6_IS_ADDR_LINKLOCAL(&v6) || (v6.s6_addr[0] & 0xfe) == 0xfc))
    return Route::Lan;
  return Route::Remote;
}

server_http::Origin parse(const std::string& base) {
  if (base.size() > 2048 || base.find_first_of("% \r\n\t") != base.npos) return {};
  auto parts = server_http::baseOrigin(base);
  const auto name = withoutRoot(parts.host);
  if (name.empty() || name.front() == '.' || name.back() == '.' || name.find("..") != name.npos ||
      parts.port == "0" || name == "app.plex.tv")
    return {};
  if (!numeric(name) && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_") != name.npos)
    return {};
  auto start = base.find('/', base.find("://") + 3);
  while (start != base.npos) {
    const auto next = base.find('/', start + 1);
    if (!identifier(base.substr(start + 1, next - start - 1))) return {};
    start = next;
  }
  return parts;
}

std::string normalized(const std::string& base, const server_http::Origin& parts) {
  const auto path = base.find('/', base.find("://") + 3);
  const auto host = parts.host.find(':') == parts.host.npos ? parts.host : "[" + parts.host + "]";
  return parts.scheme + "://" + host + ":" + parts.port + (path == base.npos ? "" : base.substr(path));
}

bool canOverride(const server_http::Origin& parts, Route route) {
  return route != Route::Relay && parts.scheme == "https" && subdomain(parts.host, ".plex.direct");
}

struct Offer {
  MovieTvEndpoint at;
  Family family;
};

std::optional<Offer> endpoint(const json& row, bool httpsRequired) {
  for (const char* key : {"local", "relay"}) {
    const auto value = row.find(key);
    if (value == row.end() || !value->is_boolean()) return {};
  }
  const auto route = flag(row, "relay") ? Route::Relay : flag(row, "local") ? Route::Lan : Route::Remote;
  auto base = text(row, "uri");
  while (!base.empty() && base.back() == '/') base.pop_back();
  const auto parts = parse(base);
  if (parts.host.empty() || ((httpsRequired || route != Route::Lan) && parts.scheme != "https") ||
      (row.contains("protocol") && text(row, "protocol") != parts.scheme))
    return {};
  const auto port = row.find("port");
  if (port != row.end() && (!port->is_number_integer() || port->dump() != parts.port)) return {};
  MovieTvEndpoint result{normalized(base, parts), route, {}};
  auto address = text(row, "address");
  if (address.size() > 2 && address.front() == '[' && address.back() == ']' &&
      address.find(':') != address.npos)
    address = address.substr(1, address.size() - 2);
  const auto advertised = numericFamily(address);
  if (port != row.end() && canOverride(parts, route) && advertised != Family::Unknown)
    result.advertisedIp = address;

  auto family = numericFamily(parts.host);
  if (family == Family::Unknown) family = advertised;
  if (family == Family::Unknown && flag(row, "IPv6")) family = Family::IPv6;
  return Offer{std::move(result), family};
}

template <typename At>
int priority(const At& at) {
  if (at.route == Route::Relay) return 3;
  if (at.route == Route::Remote) return 2;
  return at.base.compare(0, 8, "https://") == 0 ? 0 : 1;
}

std::vector<MovieTvEndpoint> offers(const json& resource) {
  const auto required = resource.find("httpsRequired");
  if (required != resource.end() && !required->is_boolean()) return {};
  std::vector<Offer> valid;
  for (const auto& row : array(resource, "connections")) {
    auto offer = endpoint(row, flag(resource, "httpsRequired"));
    if (!offer) continue;
    auto same = std::find_if(valid.begin(), valid.end(),
                             [&](const auto& old) { return old.at.base == offer->at.base; });
    if (same == valid.end()) {
      if (valid.size() == kMaxAddresses) return {};
      valid.push_back(std::move(*offer));
    } else if (same->at.route != offer->at.route || same->at.advertisedIp != offer->at.advertisedIp) {
      return {};  // Never let duplicate offers turn a relay into a direct route.
    }
  }
  // Save the family order with the offers. Keep each name and its numeric retry together.
  std::stable_sort(valid.begin(), valid.end(), [](const Offer& a, const Offer& b) {
    return std::pair{priority(a.at), a.family} < std::pair{priority(b.at), b.family};
  });
  std::vector<MovieTvEndpoint> addresses;
  for (auto& offer : valid) addresses.push_back(std::move(offer.at));
  return addresses;
}

std::string binding(const MovieTvServer& server) {
  const auto& grant = server.credentials;
  std::string value;
  for (const auto* field : {&server.machineId, &grant.userId, &grant.token})
    value += std::to_string(field->size()) + ":" + *field;
  return digest(value);
}

bool serverResource(const json& row) {
  const auto provides = "," + text(row, "provides") + ",";
  return provides.find(",server,") != provides.npos;
}

// A remote reply can beat a nearby server that is slow to wake. Give a
// better route this long from the start before settling for the reply.
constexpr auto kPreferNear = 750ms;
constexpr auto kLimit = 20s;
constexpr size_t kMaxReply = 64 * 1024;

struct Probe {
  enum class State { Waiting, Running, Missed, Answered, Verified };
  MovieTvOrigin at;
  int priority;
  State state = State::Waiting;
  std::string body = {};
  std::shared_ptr<const server_http::FileRequest> request = {};
  CURL* curl = nullptr;
};

size_t append(char* data, size_t size, size_t count, void* to) {
  auto& body = *static_cast<std::string*>(to);
  const size_t bytes = size * count;
  if (bytes > kMaxReply - body.size()) return 0;
  body.append(data, bytes);
  return bytes;
}

// At most one transfer per saved address: a numeric retry waits for its
// name to fail. The list itself is bounded when it is saved.
class Race {
 public:
  Race(const Attempts& origins, const std::string& machineId) : machine_(machineId) {
    for (const auto& at : origins) probes_.push_back({at, priority(at)});
  }
  Race(const Race&) = delete;
  ~Race() {
    for (auto& p : probes_) release(p);
    curl_multi_cleanup(multi_);
  }

  std::optional<MovieTvOrigin> run(MovieTvBrowse::Cancel cancel) {
    if (!multi_) return {};
    const auto began = Clock::now();
    bool relay = false;
    start(relay);
    while (!cancel && Clock::now() - began < kLimit) {
      int running = 0;
      if (curl_multi_perform(multi_, &running) != CURLM_OK) return {};
      collect();
      const auto* best = find(Probe::State::Verified);
      const auto* pending = find(Probe::State::Running);
      if (best && (!pending || pending->priority >= best->priority || Clock::now() - began >= kPreferNear))
        return best->at;
      if (!pending) {
        if (relay) break;
        start(relay = true);
        continue;
      }
      curl_multi_poll(multi_, nullptr, 0, 50, nullptr);
    }
    const auto* other = find(Probe::State::Answered);
    if (cancel || !other) return {};
    return other->at;
  }

 private:
  // The attempts are in order of preference.
  const Probe* find(Probe::State state) const {
    const auto it = std::find_if(probes_.begin(), probes_.end(), [&](const auto& p) { return p.state == state; });
    return it == probes_.end() ? nullptr : &*it;
  }

  void start(bool relay) {
    for (auto& p : probes_)
      if (p.at.resolveIp.empty() && (p.at.route == Route::Relay) == relay) start(p);
  }

  void start(Probe& p) {
    p.state = Probe::State::Missed;
    p.request = server_http::FileRequest::make({p.at.base, {"Accept: application/json"}, p.at.resolveIp},
                                               "/identity", {});
    p.curl = curl_easy_init();
    if (!p.request || !p.curl || !p.request->start(p.curl)) return;
    curl_easy_setopt(p.curl, CURLOPT_PRIVATE, &p);
    curl_easy_setopt(p.curl, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(p.curl, CURLOPT_WRITEDATA, &p.body);
    curl_easy_setopt(p.curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(p.curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(p.curl, CURLOPT_CONNECTTIMEOUT_MS, 1500L);
    curl_easy_setopt(p.curl, CURLOPT_TIMEOUT_MS, 8000L);
    // One stuck name lookup must not hold up the other addresses.
    curl_easy_setopt(p.curl, CURLOPT_QUICK_EXIT, 1L);
    if (curl_multi_add_handle(multi_, p.curl) == CURLM_OK) p.state = Probe::State::Running;
  }

  void release(Probe& p) {
    if (!p.curl) return;
    curl_multi_remove_handle(multi_, p.curl);
    curl_easy_cleanup(std::exchange(p.curl, nullptr));
  }

  void collect() {
    int left = 0;
    while (const auto* message = curl_multi_info_read(multi_, &left)) {
      if (message->msg != CURLMSG_DONE) continue;
      const auto code = message->data.result;
      Probe* p = nullptr;
      long status = 0, sent = 0;
      curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, &p);
      curl_easy_getinfo(p->curl, CURLINFO_RESPONSE_CODE, &status);
      curl_easy_getinfo(p->curl, CURLINFO_REQUEST_SIZE, &sent);
      release(*p);
      const bool missed = !sent && (code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_CONNECT ||
                                    code == CURLE_OPERATION_TIMEDOUT);
      p->state = missed ? Probe::State::Missed : Probe::State::Answered;
      if (code == CURLE_OK && status == 200 && machine(p->body) == machine_) p->state = Probe::State::Verified;
      const auto next = p + 1;
      if (missed && next != probes_.data() + probes_.size() && next->at.base == p->at.base &&
          next->state == Probe::State::Waiting)
        start(*next);
    }
  }

  static std::string machine(const std::string& body) {
    const auto data = json::parse(body, nullptr, false);
    return text(server_json::member(data, "MediaContainer"), "machineIdentifier");
  }

  const std::string& machine_;
  std::vector<Probe> probes_;  // fixed once made: transfers point into it
  CURLM* multi_ = curl_multi_init();
};

}  // namespace

MovieTvResult<MovieTvClient::Candidates> typedServer(const MovieTvLogin::Token& login, const std::string& device) {
  auto base = trimmed(login.address);
  const bool scheme = base.find("://") != base.npos;
  if (!scheme) base = "http://" + base;
  const auto host = server_http::host(base.substr(0, base.find_first_of("?#")));
  if (withoutRoot(host) == "app.plex.tv") return Error{Reason::UseLink};
  while (!base.empty() && base.back() == '/') base.pop_back();
  auto parts = parse(base);
  if (parts.host.empty()) return Error{Reason::InvalidAddress};
  if (!scheme) {
    const auto authority = base.substr(7, base.find('/', 7) - 7);
    const auto bracket = authority.find(']');
    if (authority.find(':', bracket == authority.npos ? 0 : bracket + 1) == authority.npos)
      parts.port = "32400";
  }
  MovieTvServer server;
  server.service = "plex";
  server.typed = normalized(base, parts);
  server.name = plexClient().service().name;
  if (parts.scheme == "https" && login.unverifiedHost == host) server.unverifiedHost = host;
  server.credentials = {"", device, trimmed(login.token), {}};
  if (!validToken(server.credentials.token)) return Error{Reason::Refused};
  return MovieTvClient::Candidates{std::move(server)};
}

// Both discovery and the account query use the same approved PIN. Only
// the resource grant travels to the media server.
std::string viewerId(const std::string& accountToken, const json& viewer) {
  const auto id = viewer.find("id");
  const auto uuid = text(viewer, "uuid");
  if (id == viewer.end() || !id->is_number_integer() || *id <= 0 || !identifier(uuid) || uuid == "0" ||
      (viewer.contains("authToken") && text(viewer, "authToken") != accountToken) ||
      (viewer.contains("restricted") && viewer.at("restricted") != false))
    return {};
  return std::string(kViewerPrefix) + digest(uuid);
}

MovieTvClient::Candidates linkedServers(const json& resources, const std::string& device,
                                        const std::string& accountToken, const json& viewer) {
  const auto user = viewerId(accountToken, viewer);
  if (!validToken(accountToken)) return {};
  std::map<std::string, int> machines, grants;
  for (const auto& resource : resources) {
    if (!serverResource(resource)) continue;
    ++machines[text(resource, "clientIdentifier")];
    ++grants[text(resource, "accessToken")];
  }
  MovieTvClient::Candidates servers;
  for (const auto& resource : resources) {
    auto owned = resource.find("owned");
    if (!serverResource(resource) || owned == resource.end() || !owned->is_boolean()) continue;
    MovieTvServer server;
    server.service = "plex";
    server.machineId = text(resource, "clientIdentifier");
    server.name = text(resource, "name");
    server.shared = !owned->get<bool>();
    // The grant must come from this resource. An owner's explicit grant
    // can match the account token; a share needs its own distinct grant.
    const auto token = text(resource, "accessToken");
    if (!identifier(server.machineId) || machines[server.machineId] != 1 || server.name.empty() ||
        !validToken(token))
      continue;
    if (server.shared && (user.empty() || token == accountToken || grants[token] != 1)) continue;
    server.addresses = offers(resource);
    if (server.addresses.empty()) continue;
    server.credentials = {server.shared ? user : "", device, token, {}};
    if (server.shared) server.credentials.grantBinding = binding(server);
    servers.push_back(std::move(server));
  }
  return servers;
}

MovieTvResult<Attempts> attempts(const MovieTvServer& server) {
  const auto& credentials = server.credentials;
  if (!validToken(credentials.token) || !identifier(credentials.deviceId)) return Error{Reason::Refused};
  const bool typed = !server.typed.empty();
  const bool first = typed && server.machineId.empty() && credentials.userId.empty();
  if (!first && !identifier(server.machineId)) return Error{Reason::WrongServer};
  if (server.service != "plex" || server.mode < MovieTvMode::Local || server.mode > MovieTvMode::Relay)
    return Error{Reason::InvalidAddress};
  const bool viewer = credentials.userId.compare(0, kViewerPrefix.size(), kViewerPrefix) == 0;
  if (server.shared) {
    if (typed || !viewer || credentials.userId.size() != kViewerPrefix.size() + 64 ||
        (credentials.plexAccount && *credentials.plexAccount == credentials.token) ||
        credentials.grantBinding != binding(server))
      return Error{Reason::Refused};
  } else if (!credentials.grantBinding.empty() || viewer) {
    return Error{Reason::Refused};
  }
  const auto& abilities = plexClient().service().abilities;
  if (typed) {
    const auto parts = parse(server.typed);
    if (parts.host.empty() || !server.addresses.empty() || server.mode == MovieTvMode::Relay ||
        (!server.unverifiedHost.empty() && (parts.scheme != "https" || parts.host != server.unverifiedHost)))
      return Error{Reason::InvalidAddress};
    const auto route = typedRoute(parts.host);
    if (!movieTvPermits(abilities, server.mode, route)) return Error{Reason::ModeBlocked};
    if (route == Route::Remote && parts.scheme != "https") return Error{Reason::InvalidAddress};
    return Attempts{{server.typed, route, {}}};
  }
  if (!server.unverifiedHost.empty() || server.addresses.empty() || server.addresses.size() > kMaxAddresses)
    return Error{Reason::InvalidAddress};
  auto addresses = server.addresses;
  // Recheck route priority without losing the family order saved at discovery.
  std::stable_sort(addresses.begin(), addresses.end(),
                   [](const auto& a, const auto& b) { return priority(a) < priority(b); });
  Attempts result;
  std::set<std::string> seen;
  for (const auto& at : addresses) {
    const auto parts = parse(at.base);
    if (parts.host.empty() || !seen.insert(normalized(at.base, parts)).second ||
        (at.route != Route::Lan && parts.scheme != "https") ||
        (!at.advertisedIp.empty() && (!canOverride(parts, at.route) || !numeric(at.advertisedIp))))
      return Error{Reason::InvalidAddress};
    if (!movieTvPermits(abilities, server.mode, at.route)) continue;
    result.push_back({at.base, at.route, {}});
    if (!at.advertisedIp.empty()) result.push_back({at.base, at.route, at.advertisedIp});
  }
  if (result.empty()) return Error{Reason::ModeBlocked};
  return result;
}

std::optional<MovieTvOrigin> nearest(const Attempts& origins, const std::string& machineId,
                                     MovieTvBrowse::Cancel cancel) {
  return Race(origins, machineId).run(cancel);
}

}  // namespace plex
