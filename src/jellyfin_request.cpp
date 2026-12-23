#include "jellyfin_login.h"

#include "platform.h"

#include <algorithm>
#include <climits>
#include <memory>
#include <string_view>

namespace jellyfin {
namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using Cancel = MovieTvBrowse::Cancel;
using server_json::json;
using server_http::Candidate;

bool quoted(const std::string& value) {
  return !value.empty() && value.size() <= 8192 &&
         std::all_of(value.begin(), value.end(), [](unsigned char c) {
           return c > 32 && c < 127 && c != '"' && c != '\\' && c != ',';
         });
}

bool validPath(std::string_view path) {
  if (path.empty() || path.front() != '/' || path.substr(0, 2) == "//" ||
      path.find_first_of("#\\") != path.npos ||
      std::any_of(path.begin(), path.end(), [](unsigned char c) { return c <= 32 || c == 127; }))
    return false;
  path = path.substr(0, path.find('?'));
  while (!path.empty()) {
    path.remove_prefix(1);
    const auto end = path.find('/');
    auto part = path.substr(0, end);
    if (part == "." || part == "..") return false;
    if (end == path.npos) break;
    path.remove_prefix(end);
  }
  return true;
}

std::string header(const std::string& device) {
  return std::string("Authorization: MediaBrowser Client=\"") + kAppTitle +
         "\", Device=\"Linux\", DeviceId=\"" + device + "\", Version=\"" VIDEOFRAMEVR_VERSION "\"";
}

template <size_t limit>
size_t append(char* data, size_t size, size_t count, void* to) {
  auto& body = *static_cast<std::string*>(to);
  const size_t bytes = size * count;
  if (bytes > limit - body.size()) return 0;
  body.append(data, bytes);
  return bytes;
}

struct Response {
  long status;
  std::string bytes;
};

enum class Purpose { Resource, Setup, Approval, Preview, Deletion };
constexpr long kTimeoutMs = 8000;

MovieTvResult<Response> fetch(Candidate at, const std::string& host, const std::string& path, Cancel cancel,
                              Method method, const json* body, Purpose purpose = Purpose::Resource,
                              long timeoutMs = kTimeoutMs, CURL* worker = nullptr) {
  if (!validPath(path) || (body && method != Method::Post)) return Error{Reason::InvalidAddress};
  Response response{};
  std::string upload;
  // A picture worker keeps its connection, never this call's buffers or options.
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(worker ? worker : curl_easy_init(),
                                                          worker ? curl_easy_reset : curl_easy_cleanup);
  if (cancel || !curl) return Error{Reason::Unreachable};
  if (method == Method::Post) {
    if (body) {
      upload = body->dump(-1, ' ', false, json::error_handler_t::replace);
      at.headers.emplace_back("Content-Type: application/json");
    }
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, upload.c_str());
  } else if (method == Method::Delete) {
    curl_easy_setopt(curl.get(), CURLOPT_CUSTOMREQUEST, "DELETE");
  }
  const auto write = purpose == Purpose::Preview ? append<4u << 20> : append<8u << 20>;
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response.bytes);
  curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 3500L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeoutMs);
  const bool get = method == Method::Get || method == Method::Title;
  const server_http::Request request{path, [&] { response.bytes.clear(); }, [&] { return cancel.load(); },
                                     host, purpose == Purpose::Resource && get};
  const auto result = server_http::perform(curl.get(), {at}, request);
  if (purpose == Purpose::Deletion) {
    if (result.code != CURLE_OK || result.elsewhere)
      return Error{method == Method::Delete ? Reason::DeleteUnknown : Reason::Unreachable};
    if (result.status == 401) return Error{Reason::Refused};
    if (result.status == 403) return Error{Reason::DeleteDenied};
    if (result.status == 404 || result.status == 410) return Error{Reason::DeleteChanged};
    if (method == Method::Delete && result.status != 204) return Error{Reason::DeleteUnknown};
    if (method == Method::Get && result.status != 200) return Error{Reason::Unreachable};
    response.status = result.status;
    return response;
  }
  if (cancel) return Error{Reason::Unreachable};
  if (result.code == CURLE_PEER_FAILED_VERIFICATION || result.code == CURLE_SSL_ISSUER_ERROR)
    return Error{Reason::Certificate, server_http::host(at.base)};
  if (result.status == 401) return Error{Reason::Refused};
  if (result.status == 403) {
    const bool playback = purpose == Purpose::Preview ||
                          (method == Method::Post && std::string_view(path).substr(path.rfind('/')) == "/PlaybackInfo");
    return Error{playback ? Reason::PlaybackDenied : Reason::AccessDenied};
  }
  if (purpose == Purpose::Preview && (result.status == 404 || result.status == 410)) return Response{};
  if (result.code == CURLE_WRITE_ERROR) return Error{Reason::InvalidReply};
  if (result.code != CURLE_OK || result.elsewhere) return Error{Reason::Unreachable};
  if (method == Method::Title && (result.status == 404 || result.status == 410))
    return Error{Reason::NoVersions};
  if (purpose == Purpose::Approval && (result.status == 404 || result.status == 410))
    return Error{Reason::Expired};
  if (result.status < 200 || result.status >= 300) return Error{Reason::Unreachable};
  response.status = result.status;
  return response;
}

MovieTvResult<json> read(Candidate at, const std::string& host, const std::string& path,
                         Cancel cancel, Method method, const json* body, Purpose purpose = Purpose::Resource) {
  at.headers.emplace_back("Accept: application/json");
  auto reply = fetch(std::move(at), host, path, cancel, method, body, purpose);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& response = std::get<Response>(reply);
  if (response.status == 204) return json(nullptr);
  auto data = json::parse(response.bytes, nullptr, false);
  if (data.is_discarded()) return Error{Reason::InvalidReply};
  return data;
}

}  // namespace

std::string encode(const std::string& value) {
  if (value.empty() || value.size() > INT_MAX) return {};
  auto* encoded = curl_easy_escape(nullptr, value.c_str(), static_cast<int>(value.size()));
  if (!encoded) return {};
  std::string result(encoded);
  curl_free(encoded);
  return result;
}

std::optional<MovieTvOrigin> directOrigin(const MovieTvServer& server) {
  if (server.typed.empty() || !server.addresses.empty() || server.shared) return {};
  const auto at = server_http::baseOrigin(server.typed);
  if (at.host.empty() || (!server.unverifiedHost.empty() &&
      (at.scheme != "https" || at.host != server.unverifiedHost))) return {};
  const auto prefix = server.typed.find('/', server.typed.find("://") + 3);
  if (prefix != server.typed.npos && !validPath(std::string_view(server.typed).substr(prefix))) return {};
  const auto route = server_http::detail::privateHost(at.host) ? MovieTvRoute::Lan : MovieTvRoute::Remote;
  return MovieTvOrigin{server.typed, route, {}};
}

std::optional<Candidate> authorizedOrigin(const MovieTvServer& server, const MovieTvOrigin& origin) {
  const auto checked = directOrigin(server);
  const auto& c = server.credentials;
  if (!checked || checked->base != origin.base || checked->route != origin.route || !origin.resolveIp.empty() ||
      !identifier(server.machineId) || !identifier(c.userId) || !identifier(c.deviceId) || !quoted(c.token))
    return {};
  return Candidate{origin.base, {header(c.deviceId) + ", Token=\"" + c.token + "\""}};
}

MovieTvResult<json> anonymous(const MovieTvServer& server, const std::string& path, Cancel cancel,
                              Method method, const json& body) {
  if (!directOrigin(server)) return Error{Reason::InvalidAddress};
  Candidate at{server.typed};
  const auto& device = server.credentials.deviceId;
  if (!device.empty()) {
    if (!identifier(device)) return Error{Reason::InvalidAddress};
    at.headers.push_back(header(device));
  }
  return read(std::move(at), server.unverifiedHost, path, cancel, method, body.is_null() ? nullptr : &body,
              Purpose::Setup);
}

MovieTvResult<json> pollApproval(const MovieTvServer& server, const std::string& secret, Cancel cancel) {
  const auto& device = server.credentials.deviceId;
  if (!directOrigin(server) || !identifier(device) || !server.credentials.token.empty())
    return Error{Reason::InvalidAddress};
  // Only this one-time poll requires a query. Keep it on the original
  // setup connection's base, out of redirects, shared caches and errors.
  const auto value = encode(secret);
  if (value.empty()) return Error{Reason::InvalidReply};
  Candidate at{server.typed, {header(device), "Cache-Control: no-store"}};
  return read(std::move(at), server.unverifiedHost, "/QuickConnect/Connect?secret=" + value,
              cancel, Method::Get, nullptr, Purpose::Approval);
}

MovieTvResult<json> request(const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& path,
                           Cancel cancel, Method method, const std::optional<json>& body) {
  auto at = authorizedOrigin(server, origin);
  if (!at) return Error{Reason::InvalidAddress};
  return read(std::move(*at), server.unverifiedHost, path, cancel, method, body ? &*body : nullptr);
}

MovieTvResult<json> request(const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& path,
                           Cancel cancel, Method method, const json& body) {
  auto at = authorizedOrigin(server, origin);
  if (!at) return Error{Reason::InvalidAddress};
  return read(std::move(*at), server.unverifiedHost, path, cancel, method, &body);
}

MovieTvResult<json> deletionRequest(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const std::string& path, Cancel cancel, Method method) {
  auto at = authorizedOrigin(server, origin);
  if (!at || (method != Method::Get && method != Method::Delete)) return Error{Reason::InvalidAddress};
  at->headers.emplace_back("Cache-Control: no-cache, no-store");
  return read(std::move(*at), server.unverifiedHost, path, cancel, method, nullptr, Purpose::Deletion);
}

MovieTvResult<std::string> pictureBytes(CURL* worker, const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const std::string& path, Cancel cancel) {
  auto at = authorizedOrigin(server, origin);
  if (!at) return Error{Reason::InvalidAddress};
  auto reply = fetch(std::move(*at), server.unverifiedHost, path, cancel, Method::Get, nullptr,
                     Purpose::Resource, kTimeoutMs, worker);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  return std::get<Response>(std::move(reply)).bytes;
}

MovieTvResult<std::string> previewBytes(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const std::string& path, Cancel cancel, long timeoutMs) {
  auto at = authorizedOrigin(server, origin);
  if (!at) return Error{Reason::InvalidAddress};
  if (timeoutMs <= 0) return Error{Reason::Unreachable};
  auto reply = fetch(std::move(*at), server.unverifiedHost, path, cancel, Method::Get, nullptr,
                     Purpose::Preview, timeoutMs);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  return std::get<Response>(std::move(reply)).bytes;
}

}  // namespace jellyfin
