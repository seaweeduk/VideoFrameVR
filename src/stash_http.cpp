// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_http.h"

#include "run_log.h"  // urlHost
#include "strings.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>

namespace {

// Where each server answered instead of its own address, in this run.
std::mutex answeredMutex;
std::map<std::string, std::string> answeredAt;

void remember(const std::string& server, const std::string& base) {
  std::lock_guard<std::mutex> lock(answeredMutex);
  answeredAt[server] = base;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimmed(const std::string& s) {
  const size_t start = s.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) return std::string();
  return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}

bool endsWith(const std::string& s, const std::string& tail) {
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// Where a URL's path starts: after "scheme://authority" (the URL's size if
// it has no path).
size_t pathStart(const std::string& url) {
  const size_t scheme = url.find("://");
  const size_t start = scheme == std::string::npos ? 0 : scheme + 3;
  return std::min(url.find_first_of("/?#", start), url.size());
}

// The path alone, without its query.
std::string pathOf(const std::string& url) {
  const size_t start = pathStart(url);
  return url.substr(start, url.find_first_of("?#", start) - start);
}

// What Stash (or a proxy in front of it) answers with; anything else is
// something else answering at that address.
bool answeredAsStash(const StashReply& r) {
  return r.code == CURLE_OK &&
         (r.status == 200 || r.status == 206 || r.status == 401 || r.status == 403 || r.status == 422);
}

// Whether "user@host:port" (a URL's authority) has a port.
bool hasPort(const std::string& authority) {
  const size_t at = authority.rfind('@');
  const std::string hostPort = at == std::string::npos ? authority : authority.substr(at + 1);
  const size_t bracket = hostPort.rfind(']');
  const size_t colon = hostPort.rfind(':');
  return colon != std::string::npos && (bracket == std::string::npos || colon > bracket);
}

}  // namespace

StashAddress::StashAddress(const std::string& typed, bool unverified) : unverified(unverified) {
  const std::string t = trimmed(typed);
  if (t.empty()) return;
  const bool scheme = t.find("://") != std::string::npos;
  server = scheme ? t : "http://" + t;
  while (!server.empty() && server.back() == '/') server.pop_back();
  if (endsWith(server, "/graphql")) server.resize(server.size() - 8);
  while (!server.empty() && server.back() == '/') server.pop_back();
  if (scheme) return;
  // Neither scheme nor path: the port Stash has by default, if none typed.
  const size_t path = pathStart(server);
  if (path != server.size()) return;
  if (server.size() > 7 && !hasPort(server.substr(7))) fallback = server + ":9999";
}

std::vector<std::string> stashTries(const std::string& typed, ServerKind kind) {
  const std::string t = trimmed(typed.substr(0, typed.find_first_of("?#")));
  if (t.empty()) return {};
  std::vector<std::string> tries;
  if (t.find("://") != std::string::npos)
    tries.push_back(StashAddress(t).server);
  else
    tries = {StashAddress("https://" + t).server, StashAddress("http://" + t).server};
  for (size_t i = 0, n = tries.size(); i < n; ++i) {
    std::string& url = tries[i];
    if (kind == ServerKind::Xbvr && endsWith(pathOf(url), "/ui")) url.resize(url.size() - 3);
    const size_t start = url.find("://") + 3, path = pathStart(url);
    if (path > start && !hasPort(url.substr(start, path - start)))
      tries.push_back(url.substr(0, path) + ":9999" + url.substr(path));
  }
  return tries;
}

std::string StashAddress::base() const {
  std::lock_guard<std::mutex> lock(answeredMutex);
  const auto it = answeredAt.find(server);
  return it == answeredAt.end() ? server : it->second;
}

std::string StashAddress::pathOn(const std::string& url) const {
  std::string path = url.find("://") != std::string::npos ? url.substr(pathStart(url)) : url;
  if (path.empty() || path[0] != '/') path.insert(0, "/");
  const std::string sub = pathOf(server);
  if (!sub.empty() && path.compare(0, sub.size(), sub) == 0 &&
      (path.size() == sub.size() || path[sub.size()] == '/' || path[sub.size()] == '?'))
    path.erase(0, sub.size());
  if (path.empty() || path[0] != '/') path.insert(0, "/");
  return path;
}

bool StashAddress::privateHost() const {
  return server_http::detail::privateHost(lower(urlHost(server)));
}

void stashSetUp(CURL* curl, const StashAddress& address) {
  server_http::detail::setUp(curl, address.privateHost(), address.unverified);
}

CURLcode stashTransfer(CURLM* multi, CURL* curl, const std::function<bool()>& stopped) {
  if (stopped()) return CURLE_ABORTED_BY_CALLBACK;
  if (!multi || curl_multi_add_handle(multi, curl) != CURLM_OK) return CURLE_FAILED_INIT;
  int running = 0;
  CURLMcode result;
  do {
    result = curl_multi_perform(multi, &running);
    if (result != CURLM_OK || !running || stopped()) break;
    result = curl_multi_poll(multi, nullptr, 0, 25, nullptr);
  } while (result == CURLM_OK && !stopped());
  CURLcode done = CURLE_FAILED_INIT;
  int left = 0;
  while (CURLMsg* message = curl_multi_info_read(multi, &left))
    if (message->msg == CURLMSG_DONE) done = message->data.result;
  curl_multi_remove_handle(multi, curl);
  if (stopped()) return CURLE_ABORTED_BY_CALLBACK;
  return result == CURLM_OK ? done : CURLE_FAILED_INIT;
}

StashReply stashPerform(CURL* curl, const StashAddress& address, const std::string& path,
                        const std::function<void()>& restart, bool pathChange,
                        const std::function<CURLcode(CURL*)>& perform) {
  stashSetUp(curl, address);
  auto run = [&](std::string base) {
    auto sameHostRedirect = [&](const std::string& url, const std::string& target) {
      if (!pathChange && pathOf(target) != pathOf(url)) return false;
      // The same request at another address (http → https): later ones
      // go there at once.
      const std::string rest = url.substr(std::min(base.size(), url.size()));
      if (!rest.empty() && target.size() > rest.size() && endsWith(target, rest)) {
        base = target.substr(0, target.size() - rest.size());
        remember(address.server, base);
      }
      return true;
    };
    return server_http::detail::run(curl, base + path, restart, perform, sameHostRedirect);
  };
  const std::string base = address.base();
  const StashReply first = run(base);
  if (address.fallback.empty() || base != address.server || answeredAsStash(first) ||
      first.code == CURLE_ABORTED_BY_CALLBACK)
    return first;
  const StashReply other = run(address.fallback);
  if (answeredAsStash(other)) remember(address.server, address.fallback);
  return other;
}

std::string stashUnreachable(CURLcode code, const StashSetupStrings& t) {
  switch (code) {
    case CURLE_COULDNT_CONNECT: return t.refused;
    case CURLE_COULDNT_RESOLVE_HOST: return t.noHost;
    case CURLE_OPERATION_TIMEDOUT: return t.timeout;
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_ISSUER_ERROR:
      return t.certificate;
    case CURLE_SSL_CONNECT_ERROR: return t.noSecure;
    case CURLE_URL_MALFORMAT:
    case CURLE_UNSUPPORTED_PROTOCOL:
      return t.badAddress;
    default: return t.unreachable;
  }
}

bool stashUntrusted(CURLcode code) {
  return code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_ISSUER_ERROR;
}

std::string stashHost(const std::string& typed) {
  return lower(urlHost(StashAddress(typed).server));
}
