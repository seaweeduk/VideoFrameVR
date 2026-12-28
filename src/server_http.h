// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <curl/curl.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace server_http {

// One address the caller trusts for this server. Supply credentials only in
// its headers. No candidate inherits headers from the handle or another try.
struct Candidate {
  std::string base;  // http(s)://host[:port][/sub-path], no query or credentials
  std::vector<std::string> headers = {};  // "Name: value", no Host override
  std::string resolveIp = {};  // optional numeric IP instead of DNS, same host and TLS
};

struct Request {
  std::string path;  // from "/", including any query, relative to the server's base
  std::function<void()> restart = {};  // clear the response before each try and redirect
  std::function<bool()> cancelled = {};
  std::string unverifiedHost = {};  // host(base) allowed to skip certificate verification
  bool followRedirects = true;  // false for a single write or an exact download endpoint
};

struct Reply {
  CURLcode code = CURLE_FAILED_INIT;
  long status = 0;
  bool elsewhere = false;  // refused redirect
  size_t candidate = 0;  // index of the last address tried
};

// Parse with the transfer's URL rules, including the effective port.
// Invalid bases return empty fields. IPv6 hosts omit the brackets.
struct Origin {
  std::string scheme, host, port;
};
Origin baseOrigin(const std::string& base);

// The host for a certificate choice, or empty for an invalid address.
std::string host(const std::string& base);

// A reset handle, for one request at a time. All requests of a job get the
// same one, so they share a connection. curl sends a request again if that
// connection turns out to be closed: one that must never be repeated needs
// a handle of its own.
using Handle = std::unique_ptr<CURL, void (*)(CURL*)>;
Handle handle();

// Lives on a job's thread as long as the job, and closes its connections.
class JobConnections {
 public:
  JobConnections();
  ~JobConnections();
  JobConnections(const JobConnections&) = delete;
};

// Blocks. Give a fresh or reset handle with method, body, timeouts and output
// set up. Only redirects within the candidate's scheme, host and effective
// port are followed. Try the next address only on lookup or connect failure
// before sending a request. Cancellation returns CURLE_ABORTED_BY_CALLBACK.
Reply perform(CURL* curl, const std::vector<Candidate>& candidates, const Request& request);

// A single file on a verified candidate, for concurrent GETs in a curl
// multi. Keep it alive until all its handles are removed. start() takes a
// reset handle. redirect() sets the next URL only for a same-origin hop.
class FileRequest {
 public:
  static std::shared_ptr<const FileRequest> make(const Candidate& at, const std::string& path,
                                                 const std::string& unverifiedHost);
  ~FileRequest();
  FileRequest(const FileRequest&) = delete;
  bool start(CURL* curl) const;
  bool redirect(CURL* curl, long status, int hop) const;

 private:
  FileRequest() = default;
  std::string url_;
  curl_slist* headers_ = nullptr;
  curl_slist* connect_ = nullptr;
  bool direct_ = false, unverified_ = false;
};

// A curl write callback: appends to the std::string in CURLOPT_WRITEDATA,
// and aborts the transfer if that would make it longer than kMax bytes.
template <size_t kMax = SIZE_MAX>
size_t append(char* data, size_t size, size_t count, void* to) {
  auto& bytes = *static_cast<std::string*>(to);
  const size_t n = size * count;
  if (bytes.size() + n > kMax) return 0;
  bytes.append(data, n);
  return n;
}

// Shared with Stash, whose existing addresses allow same-host port and
// scheme changes and remember where they led.
namespace detail {
bool privateHost(const std::string& host);
void setUp(CURL* curl, bool direct, bool unverified);
Reply run(CURL* curl, std::string url, const std::function<void()>& restart,
          const std::function<CURLcode(CURL*)>& transfer,
          const std::function<bool(const std::string&, const std::string&)>& sameHostRedirect = {},
          bool followRedirects = true);
}  // namespace detail

}  // namespace server_http
