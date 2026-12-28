// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "server_http.h"

#include <arpa/inet.h>

#include <cctype>
#include <cstdint>
#include <memory>
#include <string_view>

namespace server_http {
namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Use the same parser as the transfer. In particular, don't split an
// authority on ':' or infer the port from whether one was written.
Origin origin(const std::string& url, bool allowUser = false) {
  std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> u(curl_url(), curl_url_cleanup);
  if (!u || url.find('\0') != std::string::npos ||
      curl_url_set(u.get(), CURLUPART_URL, url.c_str(), allowUser ? 0 : CURLU_DISALLOW_USER))
    return {};
  auto part = [&](CURLUPart which, unsigned flags = 0) {
    char* text = nullptr;
    if (curl_url_get(u.get(), which, &text, flags)) return std::string();
    std::string value(text);
    curl_free(text);
    return value;
  };
  Origin o{lower(part(CURLUPART_SCHEME)), lower(part(CURLUPART_HOST)),
           part(CURLUPART_PORT, CURLU_DEFAULT_PORT)};
  if ((o.scheme != "http" && o.scheme != "https") || o.host.empty() || o.port.empty()) return {};
  if (o.host.front() == '[') {
    o.host = o.host.substr(1, o.host.size() - 2);
    const std::string zone = part(CURLUPART_ZONEID);
    if (!zone.empty()) o.host += "%" + zone;
  }
  return o;
}

}  // namespace

Origin baseOrigin(const std::string& base) {
  const size_t scheme = base.find("://");
  if (scheme == std::string::npos || scheme != base.find(':') || base.find_first_of("?#\\") != std::string::npos ||
      base.size() == scheme + 3 || base[scheme + 3] == '/')
    return {};
  return origin(base);
}

namespace {

bool redirects(long status) {
  return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

constexpr int kMaxRedirects = 5;
thread_local CURL* jobHandle = nullptr;

bool allowed(const std::string& url, const std::string& target, bool legacy) {
  const Origin from = origin(url, legacy), to = origin(target, legacy);
  return !from.host.empty() && from.host == to.host &&
         (legacy || (from.scheme == to.scheme && from.port == to.port));
}

bool validPath(const std::string& path) {
  return !path.empty() && path.front() == '/' && path.compare(0, 2, "//") != 0 &&
         path.find_first_of("#\\\0", 0, 3) == std::string::npos;
}

std::string fileUrl(std::string base, const std::string& path) {
  while (base.back() == '/') base.pop_back();
  return base + path;
}

CURLcode appendHeaders(curl_slist*& headers, const std::vector<std::string>& lines) {
  for (const std::string& line : lines) {
    const size_t colon = line.find(':');
    if (!colon || colon == std::string::npos || line.find_first_of(" \t") < colon ||
        line.find_first_of("\r\n\0", 0, 3) != std::string::npos || lower(line.substr(0, colon)) == "host")
      return CURLE_BAD_FUNCTION_ARGUMENT;
    auto* list = curl_slist_append(headers, line.c_str());
    if (!list) return CURLE_OUT_OF_MEMORY;
    headers = list;
  }
  return CURLE_OK;
}

std::string numericIp(const Origin& o, const std::string& ip) {
  in6_addr v6{};
  in_addr v4{};
  if (ip.find('\0') != std::string::npos || o.host.find_first_of(":*") != std::string::npos) return {};
  if (inet_pton(AF_INET6, ip.c_str(), &v6) == 1) return "[" + ip + "]";
  return inet_pton(AF_INET, ip.c_str(), &v4) == 1 ? ip : std::string();
}

int progress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<const Request*>(data)->cancelled() ? 1 : 0;
}

// None of the request's borrowed pointers can survive on a reusable handle.
struct Options {
  CURL* curl;
  curl_slist* headers = nullptr;
  curl_slist* resolve = nullptr;

  CURLcode resolveAt(const Origin& o, const std::string& address) {
    const auto ip = numericIp(o, address);
    if (ip.empty()) return CURLE_URL_MALFORMAT;
    const std::string rule = o.host + ":" + o.port + ":" + ip;
    resolve = curl_slist_append(nullptr, rule.c_str());
    if (!resolve) return CURLE_OUT_OF_MEMORY;
    return curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
  }

  ~Options() {
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
    curl_easy_setopt(curl, CURLOPT_RESOLVE, nullptr);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 1L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, nullptr);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, nullptr);
    curl_slist_free_all(headers);
    curl_slist_free_all(resolve);
  }
};

Reply tryAddress(CURL* curl, const Candidate& at, const Request& request, bool& retry) {
  const Origin o = baseOrigin(at.base);
  if (o.host.empty()) return {CURLE_URL_MALFORMAT};
  // CURLOPT_RESOLVE populates the DNS cache and an existing connection can
  // bypass it. Isolate both when trying an advertised IP in place of DNS.
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> fresh(nullptr, curl_easy_cleanup);
  if (!at.resolveIp.empty()) {
    fresh.reset(curl_easy_duphandle(curl));
    if (!fresh) return {};
    curl = fresh.get();
  }
  Options options{curl};
  CURLcode setup = appendHeaders(options.headers, at.headers);
  if (setup == CURLE_OK) setup = curl_easy_setopt(curl, CURLOPT_HTTPHEADER, options.headers);
  if (setup != CURLE_OK) return {setup};
  if (!at.resolveIp.empty()) {
    setup = options.resolveAt(o, at.resolveIp);
    if (setup != CURLE_OK) return {setup};
  }
  detail::setUp(curl, options.resolve || detail::privateHost(o.host), request.unverifiedHost == o.host);
  curl_easy_setopt(curl, CURLOPT_VERBOSE, 0L);
  curl_easy_setopt(curl, CURLOPT_CURLU, nullptr);
  curl_easy_setopt(curl, CURLOPT_DISALLOW_USERNAME_IN_URL, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  if (request.cancelled) {
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &request);
  }

  bool first = true;
  auto transfer = [&](CURL* c) {
    if (request.cancelled && request.cancelled()) return CURLE_ABORTED_BY_CALLBACK;
    const CURLcode code = curl_easy_perform(c);
    if (first && (code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_CONNECT ||
                  code == CURLE_OPERATION_TIMEDOUT)) {
      long sent = 0;
      retry = curl_easy_getinfo(c, CURLINFO_REQUEST_SIZE, &sent) == CURLE_OK && sent == 0;
    }
    first = false;
    return code;
  };
  return detail::run(curl, fileUrl(at.base, request.path), request.restart, transfer, {}, request.followRedirects);
}

}  // namespace

Handle handle() {
  return jobHandle ? Handle(jobHandle, curl_easy_reset) : Handle(curl_easy_init(), curl_easy_cleanup);
}

JobConnections::JobConnections() { jobHandle = curl_easy_init(); }

JobConnections::~JobConnections() {
  curl_easy_cleanup(jobHandle);
  jobHandle = nullptr;
}

std::string host(const std::string& base) {
  return baseOrigin(base).host;
}

Reply perform(CURL* curl, const std::vector<Candidate>& candidates, const Request& request) {
  if (!curl || candidates.empty()) return {CURLE_BAD_FUNCTION_ARGUMENT};
  if (!validPath(request.path)) return {CURLE_URL_MALFORMAT};
  Reply r;
  for (size_t i = 0; i < candidates.size(); ++i) {
    if (request.cancelled && request.cancelled()) {
      r.code = CURLE_ABORTED_BY_CALLBACK;
      return r;
    }
    bool retry = false;
    r = tryAddress(curl, candidates[i], request, retry);
    r.candidate = i;
    if (!retry) break;
  }
  return r;
}

std::shared_ptr<const FileRequest> FileRequest::make(const Candidate& at, const std::string& path,
                                                    const std::string& unverifiedHost) {
  const auto o = baseOrigin(at.base);
  if (o.host.empty() || !validPath(path)) return {};
  std::shared_ptr<FileRequest> file(new FileRequest);
  file->url_ = fileUrl(at.base, path);
  if (appendHeaders(file->headers_, at.headers) != CURLE_OK) return {};
  if (!at.resolveIp.empty()) {
    // RESOLVE would put this answer in the multi's shared DNS cache.
    const auto ip = numericIp(o, at.resolveIp);
    if (ip.empty()) return {};
    file->connect_ = curl_slist_append(nullptr, ("::" + ip + ":").c_str());
    if (!file->connect_) return {};
  }
  file->direct_ = file->connect_ || detail::privateHost(o.host);
  file->unverified_ = unverifiedHost == o.host;
  return file;
}

FileRequest::~FileRequest() {
  curl_slist_free_all(headers_);
  curl_slist_free_all(connect_);
}

bool FileRequest::start(CURL* curl) const {
  detail::setUp(curl, direct_, unverified_);
  return curl_easy_setopt(curl, CURLOPT_DISALLOW_USERNAME_IN_URL, 1L) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_CONNECT_TO, connect_) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers_) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_URL, url_.c_str()) == CURLE_OK;
}

bool FileRequest::redirect(CURL* curl, long status, int hop) const {
  char* target = nullptr;
  return redirects(status) && hop < kMaxRedirects &&
         curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &target) == CURLE_OK &&
         target && allowed(url_, target, false) && curl_easy_setopt(curl, CURLOPT_URL, target) == CURLE_OK;
}

bool detail::privateHost(const std::string& host) {
  if (host.empty()) return false;
  in_addr v4{};
  if (inet_pton(AF_INET, host.c_str(), &v4) == 1) {
    const uint32_t a = ntohl(v4.s_addr);
    auto in = [a](uint32_t net, int bits) { return (a >> (32 - bits)) == (net >> (32 - bits)); };
    return in(0x0A000000, 8) || in(0xAC100000, 12) || in(0xC0A80000, 16) ||  // RFC 1918
           in(0x64400000, 10) ||                                             // Tailscale, CGNAT
           in(0x7F000000, 8) || in(0xA9FE0000, 16);                          // loopback, link-local
  }
  in6_addr v6{};
  if (inet_pton(AF_INET6, host.substr(0, host.find('%')).c_str(), &v6) == 1)
    return IN6_IS_ADDR_LOOPBACK(&v6) || (v6.s6_addr[0] & 0xFE) == 0xFC || IN6_IS_ADDR_LINKLOCAL(&v6);
  auto endsWith = [&](std::string_view tail) {
    return host.size() >= tail.size() && host.compare(host.size() - tail.size(), tail.size(), tail) == 0;
  };
  return host.find('.') == std::string::npos || endsWith(".local") || endsWith(".ts.net") ||
         endsWith(".localhost");
}

void detail::setUp(CURL* curl, bool direct, bool unverified) {
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_PROXY, direct ? "" : nullptr);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, unverified ? 0L : 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, unverified ? 0L : 2L);
}

Reply detail::run(CURL* curl, std::string url, const std::function<void()>& restart,
                  const std::function<CURLcode(CURL*)>& transfer,
                  const std::function<bool(const std::string&, const std::string&)>& sameHostRedirect,
                  bool followRedirects) {
  for (int hop = 0;; ++hop) {
    Reply r;
    r.code = curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (r.code != CURLE_OK) return r;
    if (restart) restart();
    r.code = transfer ? transfer(curl) : curl_easy_perform(curl);
    if (r.code == CURLE_ABORTED_BY_CALLBACK) return r;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.status);
    if (r.code != CURLE_OK || !followRedirects || !redirects(r.status) || hop == kMaxRedirects) return r;
    char* location = nullptr;
    curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &location);
    if (!location) return r;
    const std::string target = location;
    if (!allowed(url, target, static_cast<bool>(sameHostRedirect))) {
      r.elsewhere = true;
      return r;
    }
    if (sameHostRedirect && !sameHostRedirect(url, target)) return r;
    if (r.status == 303) {
      curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, nullptr);
      curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    url = target;
  }
}

}  // namespace server_http
