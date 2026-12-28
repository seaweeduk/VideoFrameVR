// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_bridge.h"

#include "range_fingerprint.h"
#include "stash_http.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <optional>
#include <random>
#include <string_view>
#include <thread>

namespace mediabrowser {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using View = std::string_view;
using Reason = MovieTvError::Reason;
using Hls = MovieTvDelivery::Hls;
constexpr size_t kMaxSegment = 32 * 1024 * 1024;
constexpr unsigned kMissLimit = 4;
constexpr auto kRetryFor = 25s;
constexpr auto kRetryGap = 500ms;
constexpr int kSocket = SOCK_NONBLOCK | SOCK_CLOEXEC;

bool number(View text, uint64_t& n) {
  if (text.empty()) return false;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, n);
  return parsed.ec == std::errc() && parsed.ptr == end;
}

View trim(View s) {
  const auto start = s.find_first_not_of(" \t\r\n");
  if (start == s.npos) return {};
  return s.substr(start, s.find_last_not_of(" \t\r\n") + 1 - start);
}

bool same(View text, View lower) {
  return text.size() == lower.size() && std::equal(text.begin(), text.end(), lower.begin(), [](char c, char l) {
    return (c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c) == l;
  });
}

struct Range {
  std::string bytes;
  uint64_t from = 0, to = UINT64_MAX;
  bool suffix = false;

  bool parse(View value) {
    if (!bytes.empty() || !same(value.substr(0, 6), "bytes=")) return false;
    value.remove_prefix(6);
    const auto dash = value.find('-');
    if (dash == value.npos) return false;
    bytes = value;
    suffix = !dash;
    if (suffix) return number(value.substr(1), to) && to;
    return number(value.substr(0, dash), from) &&
           (dash + 1 == value.size() || (number(value.substr(dash + 1), to) && to >= from));
  }

  bool matches(const HttpRange& r) const {
    if (bytes.empty() || !r.total) return false;
    if (suffix) return r.from == r.total - std::min(r.total, to) && r.to == r.total - 1;
    return r.from == from && r.to == std::min(to, r.total - 1);
  }
};

struct Request {
  View file;
  Range range;

  bool parse(View text, const std::string& host, const std::string& prefix) {
    const auto end = text.find("\r\n");
    const auto line = text.substr(0, end);
    if (end == text.npos || line.size() <= 13 || line.substr(0, 4) != "GET " ||
        (line.substr(end - 9) != " HTTP/1.1" && line.substr(end - 9) != " HTTP/1.0")) return false;
    file = line.substr(4, end - 13);
    if (file.substr(0, prefix.size()) != prefix) return false;
    file.remove_prefix(prefix.size());
    text.remove_prefix(end + 2);
    bool local = false;
    while (text != "\r\n") {
      const auto eol = text.find("\r\n");
      const auto header = text.substr(0, eol);
      const auto colon = header.find(':');
      if (eol == text.npos || !colon || colon == header.npos) return false;
      const auto name = header.substr(0, colon);
      const auto value = trim(header.substr(colon + 1));
      if (same(name, "host")) {
        if (local || value != host) return false;
        local = true;
      } else if (same(name, "range") && !range.parse(value)) return false;
      text.remove_prefix(eol + 2);
    }
    return local;
  }
};

enum class State { Waiting, Serving, Expired, Refused, Retired };

struct Response {
  std::atomic<State>& state;
  std::atomic<uint64_t>* received;
  bool dispatched = false, headers = false, type = false, ranged = false;
  long status = 0;
  HttpRange range;
  std::string body;

  static int dispatch(void* data, char*, char*, int, int) {
    auto& r = *static_cast<Response*>(data);
    if (r.state != State::Serving) return CURL_PREREQFUNC_ABORT;
    r.dispatched = true;
    return CURL_PREREQFUNC_OK;
  }

  static size_t header(char* data, size_t size, size_t count, void* to) {
    auto& r = *static_cast<Response*>(to);
    const View line(data, size * count);
    if (line.substr(0, 5) == "HTTP/") {
      const auto space = line.find(' ');
      uint64_t code = 0;
      if (space == line.npos || !number(line.substr(space + 1, 3), code)) return 0;
      r.status = code;
    } else if (r.status >= 200 && (line == "\r\n" || line == "\n")) {
      r.headers = true;
      if (r.state != State::Serving || (r.status != 200 && r.status != 206)) return 0;
    } else if (r.status == 200 || r.status == 206 || r.status == 416) {
      const auto colon = line.find(':');
      if (colon == line.npos) return 0;
      const auto name = line.substr(0, colon);
      auto value = trim(line.substr(colon + 1));
      if (same(name, "content-range")) {
        if (r.ranged) return 0;
        r.ranged = true;
        if (r.status == 416) {
          if (!same(value.substr(0, 8), "bytes */") || !number(value.substr(8), r.range.total)) return 0;
        } else HttpRange::header(data, size, count, &r.range);
      } else if (r.status != 416 && same(name, "content-type")) {
        value = trim(value.substr(0, value.find(';')));
        if (r.type || (!same(value, "video/mp2t") && !same(value, "application/octet-stream"))) return 0;
        r.type = true;
      } else if (same(name, "content-encoding") && !same(value, "identity")) return 0;
    }
    return line.size();
  }

  static size_t write(char* data, size_t size, size_t count, void* to) {
    auto& r = *static_cast<Response*>(to);
    if (r.state != State::Serving) return 0;
    const auto n = stashAppend<kMaxSegment>(data, size, count, &r.body);
    // Both workers can download at once. mpv sees only the later burst
    // when a complete segment has passed validation.
    if (r.received) r.received->fetch_add(n, std::memory_order_relaxed);
    return n;
  }

  // Header and body checks fail a transfer as a write error.
  bool interrupted(CURLcode code) const {
    if (headers && status != 200 && status != 206) return status == 502 || status == 503 || status == 504;
    return code != CURLE_OK && code != CURLE_WRITE_ERROR && code != CURLE_ABORTED_BY_CALLBACK;
  }

  bool valid(const Range& requested) const {
    if (!headers || !type || body.empty()) return false;
    if (status == 206) {
      if (!requested.matches(range) || body.size() != range.to - range.from + 1 ||
          range.total > kMaxSegment || range.total % 188) return false;
    } else {
      // Emby sends the whole segment for mpv's open-ended range from zero.
      if (status != 200 || ranged || body.size() % 188 ||
          (!requested.bytes.empty() && requested.bytes != "0-")) return false;
    }
    // A partial read need not start or end on a TS packet boundary.
    for (size_t i = (188 - range.from % 188) % 188; i < body.size(); i += 188)
      if (body[i] != 0x47) return false;
    return true;
  }
};

class Bridge {
 public:
  server_http::Candidate at;
  std::string unverifiedHost;
  Vod vod;
  const std::shared_ptr<PlayerLoad::SegmentRetry> retry = std::make_shared<PlayerLoad::SegmentRetry>(kRetryFor.count());

  ~Bridge() {
    if (listener_ >= 0) close(listener_);
  }

  std::string open() {
    listener_ = socket(AF_INET, SOCK_STREAM | kSocket, 0);
    if (listener_ < 0) return {};
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto* address = reinterpret_cast<sockaddr*>(&local);
    socklen_t len = sizeof(local);
    if (bind(listener_, address, len) || getsockname(listener_, address, &len) || listen(listener_, 4)) return {};
    host_ = "127.0.0.1:" + std::to_string(ntohs(local.sin_port));
    try {
      std::random_device random;
      char key[33];
      for (int i = 0; i < 4; ++i) std::snprintf(key + 8 * i, 9, "%08x", static_cast<unsigned>(random()));
      prefix_ = "/" + std::string(key) + "/";
      for (auto& worker : workers_) worker = std::thread(&Bridge::serve, this);
    } catch (const std::exception&) {
      return {};
    }
    return "http://" + host_ + prefix_ + "main.m3u8";
  }

  void activate(std::function<void()> refused, std::shared_ptr<std::atomic<uint64_t>> received) {
    if (state_ != State::Waiting) return;
    refused_ = std::move(refused);
    received_ = std::move(received);
    auto expected = State::Waiting;
    state_.compare_exchange_strong(expected, State::Serving);
  }

  void cancel() {
    released_ = Clock::now();
    state_ = State::Retired;
    if (listener_ >= 0) shutdown(listener_, SHUT_RDWR);
  }

  void finish(const std::string& stop, MovieTvBrowse::Cancel cancel) {
    for (auto& worker : workers_)
      if (worker.joinable()) worker.join();
    if (cancel) return;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) return;
    // Stops are serialized. Later leases may already have spent part of
    // the shutdown budget while an earlier input was draining.
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(released_ + 2750ms - Clock::now());
    const long timeout = std::clamp(left, 1ms, 750ms).count();
    std::string discard;
    curl_easy_setopt(curl.get(), CURLOPT_CUSTOMREQUEST, "DELETE");
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeout);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, stashAppend<4096>);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &discard);
    server_http::perform(curl.get(), {at}, {stop, {}, [&] { return cancel.load(); }, unverifiedHost, false});
  }

 private:
  int listener_ = -1;
  std::string host_, prefix_;
  std::thread workers_[2];  // a segment and a concurrent seek or read-ahead
  std::function<void()> refused_;
  std::shared_ptr<std::atomic<uint64_t>> received_;
  Clock::time_point released_;
  std::atomic<State> state_{State::Waiting};
  std::atomic<unsigned> misses_{0};

  // A segment GET can start a new encoder even when seeking. DELETE can
  // succeed too early if the request has left us but hasn't started it.
  // Drain only dispatched requests to final headers, never their bodies.
  CURLcode transfer(const std::string& path, const Range& range, Response& r) {
    auto file = server_http::FileRequest::make(at, path, unverifiedHost);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!multi || !curl || !file || !file->start(curl.get())) return CURLE_FAILED_INIT;
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 3500L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 20000L);
    curl_easy_setopt(curl.get(), CURLOPT_PREREQFUNCTION, Response::dispatch);
    curl_easy_setopt(curl.get(), CURLOPT_PREREQDATA, &r);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, Response::header);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &r);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, Response::write);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &r);
    if (!range.bytes.empty()) curl_easy_setopt(curl.get(), CURLOPT_RANGE, range.bytes.c_str());
    if (curl_multi_add_handle(multi.get(), curl.get()) != CURLM_OK) return CURLE_FAILED_INIT;
    auto code = CURLE_FAILED_INIT;
    for (;;) {
      if (state_ == State::Retired && (!r.dispatched || r.headers || Clock::now() >= released_ + 1s)) break;
      int running = 0;
      if (curl_multi_perform(multi.get(), &running) != CURLM_OK) break;
      if (!running) {
        int left = 0;
        const auto* done = curl_multi_info_read(multi.get(), &left);
        if (done && done->msg == CURLMSG_DONE) code = done->data.result;
        break;
      }
      if (curl_multi_poll(multi.get(), nullptr, 0, 40, nullptr) != CURLM_OK) break;
    }
    curl_multi_remove_handle(multi.get(), curl.get());
    return code;
  }

  bool wait(int fd, short event, std::optional<Clock::time_point> until) const {
    pollfd p{fd, event, 0};
    while (until ? state_ != State::Retired && Clock::now() < *until : state_ == State::Serving) {
      const int n = poll(&p, 1, 40);
      if (n > 0) {
        // A peer that closed only its write half may still want the reply.
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        return (p.revents & event) && (until || state_ == State::Serving);
      }
      if (n < 0 && errno != EINTR) break;
    }
    return false;
  }

  bool sendBytes(int fd, View bytes, std::optional<Clock::time_point> until) const {
    while (!bytes.empty()) {
      if (!wait(fd, POLLOUT, until)) return false;
      const auto n = send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
      if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      if (n <= 0) return false;
      bytes.remove_prefix(n);
    }
    return true;
  }

  void reply(int fd, View status, View body = {}, const std::string& range = {}, bool playlist = false) const {
    auto header = "HTTP/1.1 " + std::string(status) + "\r\nConnection: close\r\nCache-Control: no-store\r\n"
                  "Content-Length: " + std::to_string(body.size()) + "\r\n";
    header += playlist ? "Content-Type: application/vnd.apple.mpegurl\r\n" :
                         "Content-Type: video/mp2t\r\nAccept-Ranges: bytes\r\n";
    if (!range.empty()) header += "Content-Range: bytes " + range + "\r\n";
    header += "\r\n";
    const std::optional<Clock::time_point> until = Clock::now() + 5s;
    if (!sendBytes(fd, header, until) || body.empty()) return;
    // Only validated segments have a non-playlist body. mpv can pause
    // reads indefinitely when its buffer fills, even during playback.
    sendBytes(fd, body, playlist ? until : std::nullopt);
  }

  void expire() {
    auto expected = State::Serving;
    if (state_.compare_exchange_strong(expected, State::Expired)) shutdown(listener_, SHUT_RDWR);
  }

  // The demuxer skips a segment that fails. Wait out a short outage, then
  // end this input: playback fails where it is instead of jumping ahead.
  void segment(int fd, const std::string& path, const Range& requested) {
    const auto until = Clock::now() + kRetryFor;
    for (;;) {
      Response r{state_, received_.get()};
      const auto code = transfer(path, requested, r);
      if (state_ != State::Serving || !r.interrupted(code)) return answer(fd, requested, r, code == CURLE_OK);
      const auto again = Clock::now() + kRetryGap;
      wait(fd, POLLIN, again);
      if (Clock::now() < again) return;  // released, or the player hung up (it can have moved on)
      if (again > until) {
        retry->expiredAt = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        expire();
        return reply(fd, "502 Bad Gateway");
      }
    }
  }

  void answer(int fd, const Range& requested, const Response& r, bool ok) {
    if (state_ == State::Retired) return;
    if (r.headers && r.status == 401) {
      // A real 401 can arrive after the other worker expired this input.
      auto expected = State::Serving;
      while (expected == State::Serving || expected == State::Expired) {
        if (!state_.compare_exchange_strong(expected, State::Refused)) continue;
        if (refused_) refused_();
        break;
      }
      return reply(fd, "401 Unauthorized");
    }
    // After an encoder expires, the demuxer can try the entire remaining
    // playlist in one read. Allow isolated misses, then stop this input only.
    if (r.headers && (r.status == 404 || r.status == 410) && ++misses_ >= kMissLimit) expire();
    if (r.headers && r.status == 403) return reply(fd, "403 Forbidden");
    if (r.headers && r.status == 416 && r.range.total && !requested.bytes.empty() &&
        !requested.suffix && requested.from >= r.range.total)
      return reply(fd, "416 Range Not Satisfiable", {}, "*/" + std::to_string(r.range.total));
    if (!ok || !r.valid(requested)) return reply(fd, "502 Bad Gateway");
    misses_.store(0, std::memory_order_relaxed);
    if (r.status == 200) return reply(fd, "200 OK", r.body);
    reply(fd, "206 Partial Content", r.body, std::to_string(r.range.from) + "-" +
          std::to_string(r.range.to) + "/" + std::to_string(r.range.total));
  }

  void read(int fd) {
    std::string text;
    const auto until = Clock::now() + 2s;
    while (text.size() < 8192 && wait(fd, POLLIN, until)) {
      char buffer[2048];
      const auto n = recv(fd, buffer, sizeof(buffer), 0);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
      if (n <= 0) return;
      text.append(buffer, n);
      if (text.find("\r\n\r\n") != text.npos) break;
    }
    Request request;
    if (state_ != State::Serving || text.size() > 8192 || !request.parse(text, host_, prefix_))
      return reply(fd, "404 Not Found");
    auto file = request.file;
    if (file == "main.m3u8") return reply(fd, "200 OK", vod.playlist, {}, true);
    const auto dot = file.find('.');
    uint64_t index = 0;
    if (dot == file.npos || file.substr(dot) != ".ts" || !number(file.substr(0, dot), index) ||
        index >= vod.segments.size() || (dot > 1 && file.front() == '0')) return reply(fd, "404 Not Found");
    segment(fd, vod.segments[index], request.range);
  }

  void serve() {
    pollfd listener{listener_, POLLIN, 0};
    while (state_ != State::Retired) {
      if (poll(&listener, 1, -1) < 0) {
        if (errno == EINTR) continue;
        break;
      }
      if (state_ == State::Retired || !(listener.revents & POLLIN)) break;
      const int fd = accept4(listener_, nullptr, nullptr, kSocket);
      if (fd < 0) {
        if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) continue;
        break;
      }
      read(fd);
      close(fd);
    }
  }
};

struct Input {
  StreamLease stop;
  std::shared_ptr<Bridge> bridge;
  ~Input() { bridge->cancel(); }
};

}  // namespace

MovieTvResult<MovieTvDelivery::Hls> prepareBridge(
    server_http::Candidate at, std::string unverifiedHost, std::string stopPath,
    const StreamCleanup& cleanup, MovieTvBrowse::Cancel cancel,
    const std::function<MovieTvResult<StreamOutput>(const server_http::Candidate&, Vod&)>& prepare) {
  auto bridge = std::make_shared<Bridge>();
  bridge->at = std::move(at);
  bridge->unverifiedHost = std::move(unverifiedHost);
  auto stop = cleanup([bridge, path = std::move(stopPath)](MovieTvBrowse::Cancel stopping) {
    bridge->finish(path, stopping);
  });
  if (!stop) return MovieTvError{Reason::Unreachable};
  StreamLease lease(new Input{std::move(stop), bridge});
  if (cancel) return MovieTvError{Reason::Unreachable};
  auto output = prepare(bridge->at, bridge->vod);
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (auto* error = std::get_if<MovieTvError>(&output)) return *error;
  auto path = bridge->open();
  if (path.empty() || cancel) return MovieTvError{Reason::Unreachable};
  return Hls{std::move(path), std::get<StreamOutput>(output), std::move(lease), Hls::Scope::Part, 0,
             [weak = std::weak_ptr<Bridge>(bridge)](auto refused, auto received) {
               if (auto active = weak.lock()) active->activate(std::move(refused), std::move(received));
             }, bridge->retry};
}

}  // namespace mediabrowser
