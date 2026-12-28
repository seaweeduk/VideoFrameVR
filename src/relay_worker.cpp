// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_worker.h"
#include "relay_transport.h"
#include "relay_media.h"
#include "relay_sync.h"
#include "local_relay.h"

#include "app_dirs.h"
#include "file_util.h"
#include "mdns.h"
#include "platform.h"
#include "settings.h"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <map>
#include <random>
#include <utility>

#ifndef VIDEOFRAMEVR_VERSION
#define VIDEOFRAMEVR_VERSION "dev"
#endif

RelayLink::Shared::Shared() : wake(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}

RelayLink::Shared::~Shared() {
  if (wake >= 0) close(wake);
}

void RelayLink::Shared::wakeWorker() {
  const uint64_t one = 1;
  if (wake >= 0 && write(wake, &one, sizeof one) < 0) {
    // Full: it is waking already.
  }
}

namespace relay {

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;
using nlohmann::json;
using Link = RelayStatus::Link;
using Sync = RelayStatus::Sync;
using Local = RelayStatus::Local;
using LocalAction = RelayLink::Shared::LocalAction;

constexpr const char* kService = "_videoframevr._tcp.local";
constexpr auto kQueryFirstGap = seconds(1);   // between the first two queries, doubling each time
constexpr auto kQueryMostGap = seconds(60);
constexpr auto kStartup = milliseconds(2800);  // shared by all saved PCs, through ready
constexpr auto kNotFoundAfter = seconds(20);  // looking this long: the setting says what to check
constexpr auto kConnectTimeout = milliseconds(3000);
constexpr auto kHandshakeTimeout = milliseconds(6000);
constexpr auto kPingEvery = seconds(10);
constexpr auto kSilence = seconds(30);        // a connection heard nothing from this long is dead
constexpr auto kAfterWake = seconds(5);       // ... after a sleep, a ping must be answered in this
constexpr auto kCodeLife = seconds(120);
constexpr auto kCodeLimit = kCodeLife + seconds(5);  // grace for the last reply
constexpr auto kRetryFirstGap = seconds(1);
constexpr auto kRetryMostGap = seconds(30);
constexpr auto kSteady = seconds(30);         // connected this long: the next retry is quick again
constexpr auto kSendEvery = milliseconds(1000);
constexpr auto kChangeGap = milliseconds(100);  // as the DeoVR remote's
constexpr auto kWakeCheck = seconds(5);       // a sleep noticed this soon while not connected
constexpr long kDetailsTimeoutMs = 30000;     // Relay finds the stream while asked
constexpr size_t kMaxMessage = 64 << 10;
constexpr size_t kMaxDetails = 4 << 20;
constexpr long kListsTimeoutMs = 15000;
constexpr long kPictureTimeoutMs = 20000;     // Relay fetches it while asked
constexpr auto kListsAgain = seconds(10);     // lists that couldn't be read, asked again while shown

std::string lower(std::string text) {
  for (char& c : text) c = std::tolower(static_cast<unsigned char>(c));
  return text;
}

// The home network's addresses, the only ones connected to (RFC 1918,
// link-local, loopback).
bool privateAddress(const std::string& dotted) {
  in_addr a{};
  if (inet_pton(AF_INET, dotted.c_str(), &a) != 1) return false;
  const uint32_t ip = ntohl(a.s_addr);
  return (ip >> 24) == 10 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168) ||
         (ip >> 16) == (169u << 8 | 254) || (ip >> 24) == 127;
}

// Seconds the system has slept since the worker started: CLOCK_BOOTTIME
// goes on through a suspend, CLOCK_MONOTONIC doesn't.
double slept() {
  timespec boot{}, mono{};
  clock_gettime(CLOCK_BOOTTIME, &boot);
  clock_gettime(CLOCK_MONOTONIC, &mono);
  return (boot.tv_sec - mono.tv_sec) + (boot.tv_nsec - mono.tv_nsec) / 1e9;
}

std::string text(const json& object, const char* key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// A message's lists `revision`; none if it has none.
std::optional<uint64_t> revisionOf(const json& message) {
  const auto it = message.find("revision");
  if (it == message.end() || !it->is_number_unsigned()) return std::nullopt;
  return it->get<uint64_t>();
}

// --- Pairings, kept in relay.json, readable only by the user ---

struct Pairing {
  std::string id, name, address, token;
  int port = 0;
  std::string pin;
  enum class Sharing { Off, Pending, Current } sharing = Sharing::Off;
  bool shares() const { return sharing != Sharing::Off; }
};

// Only the worker uses this. Commit a permission change here before
// sending anything, in order with address changes and forgetting a PC.
class Store {
 public:
  static Store& get() {
    static Store store;
    store.writes_ = settingsHeld() ? Writes::Held : Writes::Allowed;
    return store;
  }
  void commit() {
    if (std::exchange(writes_, Writes::Allowed) == Writes::Pending) save();
  }
  void discard() {
    if (writes_ != Writes::Pending) return;
    Store persisted;
    for (const auto& [id, pc] : saved_) {
      const auto* old = persisted.pairing(id);
      if (!old || old->pin != pc.pin || old->token != pc.token) forgetMedia(id);
    }
    *this = std::move(persisted);
  }
  bool held() const { return writes_ != Writes::Allowed; }
  const std::string& device() {
    // Discovery alone, including a cancelled setup, needs no identity on disk.
    if (device_.size() < 16) {
      std::random_device random;
      char hex[33];
      for (int i = 0; i < 4; ++i) std::snprintf(hex + 8 * i, 9, "%08x", static_cast<unsigned>(random()));
      device_ = hex;
      save();
    }
    return device_;
  }
  const std::string& preferred() const { return preferred_; }
  bool saveFailed() const { return saveFailed_; }
  void retrySave() {
    if (saveFailed_) save();
  }
  const std::map<std::string, Pairing>& saved() const { return saved_; }
  const Pairing* pairing(const std::string& id) const {
    const auto it = saved_.find(id);
    return it == saved_.end() ? nullptr : &it->second;
  }
  void prefer(const std::string& id) {
    if (preferred_ == id || (!id.empty() && !pairing(id))) return;
    preferred_ = id;
    save();
  }
  void pair(Pairing p) {
    if (const auto* old = pairing(p.id); old && old->name == p.name && old->token == p.token &&
        old->address == p.address && old->port == p.port && old->pin == p.pin && old->sharing == p.sharing) return;
    // An endpoint can be reassigned. Don't try another PC's pairing there
    // on the next switch; rediscover that PC by id instead.
    for (auto& [id, other] : saved_)
      if (id != p.id && other.address == p.address && other.port == p.port) other.address.clear();
    saved_[p.id] = std::move(p);
    save();
  }
  void sharing(const std::string& id, Pairing::Sharing value) {
    auto& p = saved_.at(id);
    if (p.sharing == value && !saveFailed_) return;
    const auto previous = p.sharing;
    p.sharing = value;
    save();
    // A failed grant can't authorize a transfer. A failed revocation
    // still stops this session and the menu warns about the next one.
    if (saveFailed_ && previous == Pairing::Sharing::Off) p.sharing = previous;
  }
  void forget(const std::string& id) {
    if (!saved_.erase(id)) return;
    forgetMedia(id);
    if (id == preferred_) preferred_.clear();
    save();
  }

 private:
  void read(const json& c) {
    Pairing p{text(c, "id"), text(c, "name"), text(c, "address"), text(c, "credential")};
    p.pin = text(c, "certificate");
    if (p.pin.size() != 64) return;
    if (const auto port = c.find("port"); port != c.end() && port->is_number_integer())
      p.port = port->get<int>();
    if (const auto v = c.find("subscriptions"); v != c.end() && v->is_number_unsigned() &&
        *v == SubscriptionSync::kVersion)
      p.sharing = c.contains("pending") && c["pending"] == true ? Pairing::Sharing::Pending
                                                              : Pairing::Sharing::Current;
    if (!p.id.empty() && !p.token.empty()) saved_[p.id] = std::move(p);
  }
  Store() {
    std::ifstream in(file());
    const json j = json::parse(in, nullptr, false);
    if (j.is_object()) {
      device_ = text(j, "device");
      if (const auto pcs = j.find("relays"); pcs != j.end() && pcs->is_array()) {
        for (const auto& pc : *pcs) read(pc);
        if (const auto id = text(j, "selected"); pairing(id)) preferred_ = id;
      }
    }
  }
  static std::filesystem::path file() { return configDir() / "relay.json"; }
  void save() {
    if (held()) {
      writes_ = Writes::Pending;
      return;
    }
    json j = {{"device", device_}, {"selected", preferred_}, {"relays", json::array()}};
    for (const auto& [id, p] : saved_) {
      json pc = {{"id", id}, {"name", p.name}, {"address", p.address}, {"port", p.port},
                 {"credential", p.token}, {"certificate", p.pin}};
      if (p.shares()) pc["subscriptions"] = SubscriptionSync::kVersion;
      if (p.sharing == Pairing::Sharing::Pending) pc["pending"] = true;
      j["relays"].push_back(std::move(pc));
    }
    const auto dir = file().parent_path();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    saveFailed_ = ec || chmod(dir.c_str(), 0700) != 0 ||
                  !replaceFile(file(), j.dump(2, ' ', false, json::error_handler_t::replace), true);
  }
  enum class Writes { Allowed, Held, Pending } writes_ = Writes::Allowed;
  bool saveFailed_ = false;
  std::string device_, preferred_;
  std::map<std::string, Pairing> saved_;
};

// --- Finding it: DNS-SD over mDNS ---

struct Target {
  std::string id, name, address;
  int port = 0;
  std::shared_ptr<const Peer> pc;
  std::string origin() const {
    return pc ? "https://" + pc->authority : "http://127.0.0.1:" + std::to_string(port);
  }
  bool sameAddress(const Target& t) const { return address == t.address && port == t.port; }
};

class Browser {
 public:
  ~Browser() { close(); }
  // A socket on mDNS's port, to hear announcements too; else any port
  // (the answers come back to it alone). False if neither.
  bool open() {
    if (fd_ >= 0) return true;
    fd_ = mdns::listeningSocket();
    if (fd_ < 0) {
      fd_ = mdns::multicastSocket();
      if (fd_ >= 0) std::printf("Relay: mDNS's port is taken; asking from another\n");
    }
    return fd_ >= 0;
  }
  void close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    instances_.clear();
    addresses_.clear();
  }
  int fd() const { return fd_; }
  bool expire(Clock::time_point now) {
    const auto count = instances_.size();
    for (auto it = instances_.begin(); it != instances_.end();)
      it = now >= it->second.until ? instances_.erase(it) : std::next(it);
    return instances_.size() != count;
  }
  void query() {
    mdns::sendToEach(fd_, mdns::kGroup, mdns::kPort, mdns::question(kService, mdns::PTR));
    // Those heard of without where they are: asked for that too.
    for (const auto& [key, i] : instances_) {
      if (!i.port || i.id.empty()) {
        mdns::sendToEach(fd_, mdns::kGroup, mdns::kPort, mdns::question(i.full, mdns::SRV));
        mdns::sendToEach(fd_, mdns::kGroup, mdns::kPort, mdns::question(i.full, mdns::TXT));
      } else if (!addresses_.count(i.target)) {
        mdns::sendToEach(fd_, mdns::kGroup, mdns::kPort, mdns::question(i.target, mdns::A));
      }
    }
  }
  // Every answer waiting; true if one told of a PC running Relay.
  bool read() {
    bool heard = false;
    char buffer[9000];
    for (;;) {
      const ssize_t n = recv(fd_, buffer, sizeof buffer, 0);
      if (n < 0) break;
      for (const mdns::Record& r : mdns::records(std::string(buffer, static_cast<size_t>(n)))) {
        if (r.type == mdns::PTR && r.owner == kService) {
          const std::string key = lower(r.name), suffix = std::string(".") + kService;
          if (key.size() <= suffix.size() || key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
          if (r.goodbye) {
            instances_.erase(key);
            heard = true;
            continue;
          }
          Instance& i = instances_[key];
          i.until = Clock::now() + seconds(15);
          i.full = r.name;
          i.name = r.name.substr(0, r.name.size() - suffix.size());
          heard = true;
        } else if (r.type == mdns::SRV) {
          if (auto it = instances_.find(r.owner); it != instances_.end()) {
            it->second.port = r.port;
            it->second.target = r.name;
            heard = true;
          }
        } else if (r.type == mdns::TXT) {
          if (auto it = instances_.find(r.owner); it != instances_.end()) {
            for (const std::string& t : r.texts)
              if (t.rfind("id=", 0) == 0) it->second.id = t.substr(3);
            heard = true;
          }
        } else if (r.type == mdns::A && privateAddress(r.address)) {
          if (addresses_[r.owner] != r.address) heard = true;
          addresses_[r.owner] = r.address;
        }
      }
    }
    return heard;
  }
  // Those whose id, port and private address are known, by name.
  std::vector<Target> found() const {
    std::vector<Target> out;
    for (const auto& [key, i] : instances_) {
      const auto a = addresses_.find(i.target);
      if (i.id.size() != 32 || i.id.find_first_not_of("0123456789abcdef") != std::string::npos ||
          !i.port || a == addresses_.end()) continue;
      if (std::any_of(out.begin(), out.end(), [&](const Target& t) { return t.id == i.id; })) continue;
      out.push_back({i.id, i.name, a->second, i.port});
    }
    std::sort(out.begin(), out.end(), [](const Target& a, const Target& b) { return a.name < b.name; });
    return out;
  }
  // Prefer discovery, then the last address, unless another PC has it now.
  std::optional<Target> resolve(Target last) const {
    const auto pcs = found();
    for (const auto& t : pcs)
      if (t.id == last.id) last = t;
    if (!privateAddress(last.address) || last.port <= 0 || last.port > 65535) return {};
    for (const auto& t : pcs)
      if (t.id != last.id && t.sameAddress(last)) return {};
    return last;
  }
  // Don't drop a new address that arrived while the old one was silent.
  void drop(const Target& failed) {
    for (const auto& pc : found())
      if (pc.id == failed.id && !pc.sameAddress(failed)) return;
    for (auto it = instances_.begin(); it != instances_.end();)
      it = it->second.id == failed.id ? instances_.erase(it) : std::next(it);
  }

 private:
  struct Instance {
    std::string full, name, target, id;
    int port = 0;
    Clock::time_point until;
  };
  int fd_ = -1;
  std::map<std::string, Instance> instances_;    // by the instance's name, lower case
  std::map<std::string, std::string> addresses_;  // a host's private IPv4 address
};

// --- The connection: a WebSocket by libcurl's connect-only API ---

class Socket {
 public:
  explicit Socket(CURLM* multi) : multi_(multi) {}
  ~Socket() { close(); }
  bool connected() const { return fd_ >= 0; }
  int fd() const { return fd_; }
  bool waitingToSend() const { return !out_.empty(); }
  // Upgrade on the worker's poll, so discovery, cancellation and the
  // deadline for the whole handshake can interrupt even a silent PC.
  bool channel(std::string& pin, std::array<unsigned char, 32>& binding) const {
    if (!bound_) return false;
    pin = certificate_;
    binding = binding_;
    return true;
  }
  void connect(const Target& t, bool pairing = false) {
    close();
    curl_ = curl_easy_init();
    if (!curl_) return;
    peer_ = t.pc;
    if (peer_ && !peer_->configure(curl_, pairing)) return close();
    // libcurl exposes the TLS session only while the transfer is active.
    // Capture the binding during the upgrade, before connect-only detaches it.
    if (pairing) {
      curl_easy_setopt(curl_, CURLOPT_HEADERFUNCTION, upgrade);
      curl_easy_setopt(curl_, CURLOPT_HEADERDATA, this);
    }
    const std::string url = "ws" + t.origin().substr(4) + "/vfvr/v1/link";
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(kConnectTimeout.count()));
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(kHandshakeTimeout.count()));
    curl_easy_setopt(curl_, CURLOPT_NOPROXY, "*");
    if (curl_multi_add_handle(multi_, curl_) != CURLM_OK) close();
  }
  void ended(CURL* easy, CURLcode result) {
    if (easy != curl_) return;
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (result == CURLE_OK) curl_easy_getinfo(curl_, CURLINFO_ACTIVESOCKET, &socket);
    if (result != CURLE_OK || socket == CURL_SOCKET_BAD) {
      std::printf("Relay: can't connect (%s)\n", curl_easy_strerror(result));
      close();
      return;
    }
    fd_ = static_cast<int>(socket);
  }
  bool failed() const { return !curl_; }
  void close() {
    if (curl_) {
      curl_multi_remove_handle(multi_, curl_);
      curl_easy_cleanup(curl_);
    }
    curl_ = nullptr;
    bound_ = false;
    peer_.reset();
    fd_ = -1;
    message_.clear();
    out_.clear();
  }
  // Queued and sent as far as the socket takes; false if the connection broke.
  bool send(const std::string& payload, unsigned flags = CURLWS_TEXT) {
    out_.push_back({payload, flags, 0});
    return flush();
  }
  bool flush() {
    while (!out_.empty()) {
      Frame& f = out_.front();
      size_t sent = 0;
      const CURLcode result =
          curl_ws_send(curl_, f.payload.data() + f.at, f.payload.size() - f.at, &sent, 0, f.flags);
      if (result == CURLE_AGAIN) return true;  // the same again once it can write
      if (result != CURLE_OK) return false;
      f.at += sent;
      if (f.at >= f.payload.size()) out_.pop_front();
    }
    return true;
  }
  // Whole text messages received, into `messages`; `heard` set when any
  // frame came. False when the connection closed or broke.
  bool read(std::vector<std::string>& messages, bool& heard) {
    char buffer[16 * 1024];
    for (;;) {
      size_t got = 0;
      const curl_ws_frame* meta = nullptr;
      const CURLcode result = curl_ws_recv(curl_, buffer, sizeof buffer, &got, &meta);
      if (result == CURLE_AGAIN) return true;
      if (result != CURLE_OK || !meta) return false;
      heard = true;
      if (meta->flags & CURLWS_CLOSE) return false;
      if (!(meta->flags & (CURLWS_TEXT | CURLWS_BINARY | CURLWS_CONT))) continue;  // ping or pong
      if (message_.size() + got > kMaxMessage) return false;
      message_.append(buffer, got);
      if (meta->bytesleft == 0 && !(meta->flags & CURLWS_CONT)) {
        messages.push_back(std::move(message_));
        message_.clear();
      }
    }
  }

 private:
  bool bound_ = false;
  std::string certificate_;
  std::array<unsigned char, 32> binding_{};
  static size_t upgrade(char*, size_t size, size_t count, void* user) {
    auto& self = *static_cast<Socket*>(user);
    if (!self.bound_) self.bound_ = Peer::channel(self.curl_, self.certificate_, self.binding_);
    return self.bound_ ? size * count : 0;
  }
  struct Frame {
    std::string payload;
    unsigned flags;
    size_t at;
  };
  CURLM* multi_;
  CURL* curl_ = nullptr;
  std::shared_ptr<const Peer> peer_;
  int fd_ = -1;
  std::string message_;  // a message arriving in parts
  std::deque<Frame> out_;
};

// --- What is asked of Relay's HTTP server while the link goes on ---

// One request at Relay's own address on the worker's multi handle
// (Multi), with its token: its body up to `most` bytes, and its ETag.
class Request {
 public:
  // One that `keeps` leaves its connection open for its next request, until close().
  explicit Request(CURLM* multi, bool keeps = false) : multi_(multi), keeps_(keeps) {}
  ~Request() { close(); }
  Request(const Request&) = delete;
  Request& operator=(const Request&) = delete;
  bool busy() const { return easy_ != nullptr; }
  void close() {
    cancel();
    if (kept_) curl_share_cleanup(kept_);
    kept_ = nullptr;
  }
  void cancel() {
    if (!easy_) return;
    curl_multi_remove_handle(multi_, easy_);
    curl_easy_cleanup(easy_);
    curl_slist_free_all(headers_);
    easy_ = nullptr;
    peer_.reset();
    headers_ = nullptr;
    body_.clear();
    ended_.reset();
  }
  void ask(const Target& target, const std::string& url, const std::string& token, long timeoutMs, size_t most,
           const std::string& etag = {}, const std::string* post = nullptr,
           const std::vector<const char*>& wishes = {}) {
    cancel();
    easy_ = curl_easy_init();
    if (!easy_) return;
    peer_ = target.pc;
    if (url.rfind(target.origin() + "/", 0) != 0 || (peer_ && !peer_->configure(easy_))) return cancel();
    if (keeps_) {
      if (!kept_ && (kept_ = curl_share_init()))
        curl_share_setopt(kept_, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
      curl_easy_setopt(easy_, CURLOPT_SHARE, kept_);
      curl_easy_setopt(easy_, CURLOPT_FRESH_CONNECT, 0L);  // it holds only this PC's
    }
    body_.clear();
    etag_.clear();
    encoded_ = false;
    post_ = post != nullptr;
    most_ = most;
    headers_ = curl_slist_append(nullptr, ("Authorization: Bearer " + token).c_str());
    headers_ = curl_slist_append(headers_, "Accept: application/json");
    for (const char* wish : wishes) headers_ = curl_slist_append(headers_, wish);
    if (!etag.empty()) headers_ = curl_slist_append(headers_, ("If-None-Match: " + etag).c_str());
    if (post) {
      headers_ = curl_slist_append(headers_, "Content-Type: application/json");
      headers_ = curl_slist_append(headers_, "Expect:");
      curl_easy_setopt(easy_, CURLOPT_POSTFIELDSIZE, static_cast<long>(post->size()));
      if (curl_easy_setopt(easy_, CURLOPT_COPYPOSTFIELDS, post->c_str()) != CURLE_OK) {
        cancel();
        return;
      }
    }
    curl_easy_setopt(easy_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy_, CURLOPT_HTTPHEADER, headers_);
    curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy_, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(easy_, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(kConnectTimeout.count()));
    curl_easy_setopt(easy_, CURLOPT_TIMEOUT_MS, timeoutMs);
    if (!most) curl_easy_setopt(easy_, CURLOPT_NOBODY, 1L);  // HEAD
    curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(easy_, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(easy_, CURLOPT_HEADERFUNCTION, header);
    curl_easy_setopt(easy_, CURLOPT_HEADERDATA, this);
    if (curl_multi_add_handle(multi_, easy_) != CURLM_OK) cancel();
  }
  // Its transfer ended, if `easy` is its own (Multi::perform()).
  void ended(CURL* easy, CURLcode result) {
    if (easy_ && easy == easy_) ended_ = result;
  }
  struct Answer {
    CURLcode result;
    long status;
    std::string body, etag;
    std::string frames, step;  // of a chat picture
  };
  // The answer once it has come.
  std::optional<Answer> take() {
    if (!easy_ || !ended_) return std::nullopt;
    Answer a{*ended_, 0, std::move(body_), std::move(etag_), {}, {}};
    curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &a.status);
    curl_header* found;
    if (curl_easy_header(easy_, "X-VideoFrameVR-Frames", 0, CURLH_HEADER, -1, &found) == CURLHE_OK)
      a.frames = found->value;
    if (curl_easy_header(easy_, "X-VideoFrameVR-Step", 0, CURLH_HEADER, -1, &found) == CURLHE_OK)
      a.step = found->value;
    if (post_ && a.status == 200) {
      char* type = nullptr;
      curl_easy_getinfo(easy_, CURLINFO_CONTENT_TYPE, &type);
      const auto mime = lower(type ? type : "");
      if (encoded_ || mime.substr(0, mime.find(';')) != "application/json") a.status = 0;
    }
    cancel();
    return a;
  }

 private:
  static size_t collect(char* data, size_t size, size_t count, void* self) {
    Request& g = *static_cast<Request*>(self);
    if (g.body_.size() + size * count > g.most_) return 0;
    g.body_.append(data, size * count);
    return size * count;
  }
  static size_t header(char* data, size_t size, size_t count, void* self) {
    const std::string line(data, size * count);
    auto& r = *static_cast<Request*>(self);
    if (r.post_) {
      if (lower(line.substr(0, 17)) == "content-encoding:") r.encoded_ = true;
    } else if (line.size() > 5 && lower(line.substr(0, 5)) == "etag:") {
      std::string tag = line.substr(5);
      tag.erase(0, tag.find_first_not_of(" \t"));
      tag.erase(tag.find_last_not_of(" \t\r\n") + 1);
      r.etag_ = tag;
    }
    return size * count;
  }
  CURLM* multi_;
  const bool keeps_;
  CURLSH* kept_ = nullptr;  // its open connection
  CURL* easy_ = nullptr;
  curl_slist* headers_ = nullptr;
  std::string body_, etag_;
  size_t most_ = 0;
  bool post_ = false, encoded_ = false;
  std::shared_ptr<const Peer> peer_;
  std::optional<CURLcode> ended_;
};

// The worker's multi handle, which its requests share and its poll waits on.
struct Multi {
  CURLM* handle = curl_multi_init();
  Multi() = default;
  Multi(const Multi&) = delete;
  Multi& operator=(const Multi&) = delete;
  ~Multi() {
    if (handle) curl_multi_cleanup(handle);
  }
  void perform(Socket& socket, std::initializer_list<Request*> requests) {
    int running = 0, left = 0;
    curl_multi_perform(handle, &running);
    while (CURLMsg* msg = curl_multi_info_read(handle, &left))
      if (msg->msg == CURLMSG_DONE) {
        for (Request* r : requests) r->ended(msg->easy_handle, msg->data.result);
        socket.ended(msg->easy_handle, msg->data.result);
      }
  }
};

// A video's details, for Relay's open or a card pressed.
class Details {
 public:
  explicit Details(CURLM* multi) : get_(multi) {}
  Request& get() { return get_; }
  void cancel() { get_.cancel(); }
  void ask(const Target& target, const std::string& url, const std::string& token, std::string request, std::optional<uint64_t> press,
           bool sponsorBlock, int streamHeight = 0) {
    std::vector<const char*> wishes{"X-VideoFrameVR-Late-Preview: 1"};
    if (sponsorBlock) wishes.push_back("X-VideoFrameVR-SponsorBlock: 1");
    std::string height;
    if (streamHeight) {
      height = "X-VideoFrameVR-Preferred-Height: " + std::to_string(streamHeight);
      wishes.push_back(height.c_str());
    }
    get_.ask(target, url, token, kDetailsTimeoutMs, kMaxDetails, {}, nullptr, wishes);
    sponsorBlock_ = sponsorBlock;
    request_ = std::move(request);
    press_ = press;
  }
  // The answer once it has come: its request or press, and the details or why not.
  std::optional<RelayLink::Opened> take(const std::string& issuer, const std::vector<std::string>& codecs) {
    std::optional<Request::Answer> a = get_.take();
    if (!a) return std::nullopt;
    RelayLink::Opened o;
    o.request = std::move(request_);
    o.press = press_;
    if (a->result != CURLE_OK) {
      std::printf("Relay: the video's details didn't come (%s)\n", curl_easy_strerror(a->result));
      o.details = deovr::Unplayable{"unreachable", {}, {}};
    } else if (a->status != 200) {
      std::printf("Relay: the video's details were refused (HTTP %ld)\n", a->status);
      o.details = deovr::Unplayable{"refused", {}, {}};
    } else {
      o.details = deovr::readDetails(a->body, issuer, codecs, sponsorBlock_);
    }
    return o;
  }

 private:
  Request get_;
  bool sponsorBlock_ = false;
  std::string request_;
  std::optional<uint64_t> press_;
};

// --- The worker ---

std::string systemName() {
  std::string id;
  std::ifstream release("/etc/os-release");
  for (std::string line; std::getline(release, line);)
    if (line.rfind("ID=", 0) == 0) {
      id = line.substr(3);
      id.erase(std::remove(id.begin(), id.end(), '"'), id.end());
    }
  utsname u{};
  std::string machine = uname(&u) == 0 ? u.machine : "";
  if (machine == "aarch64") machine = "arm64";
  return (id.empty() ? "linux" : id) + "-" + machine;
}

std::string statusJson(const RelayLink::Report& r) {
  nlohmann::ordered_json j;
  j["type"] = "status";
  if (!r.open) {
    j["playerState"] = 1;
    if (!r.reason.empty()) {
      if (!r.request.empty()) j["request"] = r.request;
      if (!r.title.empty()) j["title"] = r.title;
      j["failed"] = true;
      j["reason"] = r.reason;
    }
    return j.dump();
  }
  j["path"] = r.path;
  j["duration"] = r.duration;
  j["currentTime"] = std::round(r.position * 1000) / 1000;
  j["playbackSpeed"] = 1.0;
  j["playerState"] = r.playerState;
  if (!r.id.empty()) j["id"] = r.id;
  j["title"] = r.title;
  if (!r.request.empty()) j["request"] = r.request;
  j["live"] = r.live;
  if (r.live) j["atLive"] = r.atLive;
  if (r.behindLive) j["behindLive"] = std::round(*r.behindLive * 10) / 10;
  j["loading"] = r.loading;
  j["buffering"] = r.buffering;
  j["failed"] = !r.reason.empty();
  j["reason"] = r.reason.empty() ? nlohmann::ordered_json() : nlohmann::ordered_json(r.reason);
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

class Worker {
 public:
  explicit Worker(RelayLink::Shared& shared) : s_(shared) {}
  void run();

 private:
  // The lifecycle (RelayStatus::Link), with what each state needs.
  struct Looking {
    Clock::time_point since;
  };
  struct Linked {
    enum class Phase { Check, Upgrade, Hello, Pair, Code, Proof, Approval, Up } phase = Phase::Check;
    Target target;
    std::string candidate;
    std::array<unsigned char, 32> binding{};
    Login login{nullptr, relay_pair_cancel};
    Clock::time_point deadline, codeAt, upAt, heardAt, pingAt;
    std::shared_ptr<RelayLink::Shared::Chat> chat;  // as last asked for on this connection
    bool connecting() const { return phase == Phase::Check || phase == Phase::Upgrade ||
                                     phase == Phase::Hello || phase == Phase::Pair; }
    bool pairing() const { return !connecting() && phase != Phase::Up; }
  };
  struct Waiting {
    Clock::time_point retryAt;
  };
  struct Refused {
    std::optional<std::string> message;
    Target target;
  };
  struct Launching {};
  std::variant<Looking, Linked, Waiting, Refused, Launching> state_;

  // Transitions.
  void disconnect();
  void select(const std::string& id);
  void start(Clock::time_point now);
  void look(Clock::time_point now);
  void connect(const Target& target, Clock::time_point deadline);
  void handshake(Linked& l, Clock::time_point now);
  void failed(const Target& target, Clock::time_point now, bool unpaired = false);
  void lose(const char* why, Clock::time_point now);  // the connection: waiting to retry
  void refuse(std::optional<std::string> message, const Target& target);
  void retry(Clock::time_point now);

  void publish(Link link, const std::string& name = {});
  void post(RelayLink::Event event);
  void takeAsked(Clock::time_point now);
  void askLocal(LocalAction action, Clock::time_point now);
  void supervise(Clock::time_point now);
  void leaveLocal(Clock::time_point now);
  const std::string* token(const Linked& l) const;
  void setSharing(const RelayLink::Shared::Sharing& choice);
  void syncChanged();
  void exchange(const Linked& l);
  void discover(Clock::time_point now);
  void takePress(const Linked* l);
  void browsePage(const Linked& l, Clock::time_point now);
  // The lists: asked for while the page shows and they are stale, and read.
  void readLists(const Linked& l, Clock::time_point now);
  void takeLists(Clock::time_point now);
  void listsSaid(const Linked& l, std::optional<uint64_t> revision);  // ready, paired, a lists push
  void listsDropped();  // the connection's gone: what was being read is stale
  void clearLists();
  void readPictures(const Linked& l);
  void publishLists();
  void browse(Clock::time_point now);
  void serve(Linked& l, Clock::time_point now);
  void receive(Linked& l, const std::string& message, Clock::time_point now);
  void openAsked(const Linked& l, const std::string& url, const std::string& request,
                 bool live, std::optional<uint64_t> press = {});
  void sendHello(const std::array<unsigned char, 64>* proof = nullptr);
  void sendStatus(Linked& l);
  Clock::time_point nextWake(Clock::time_point now) const;

  RelayLink::Shared& s_;
  Store& store_ = Store::get();
  // Only startup can fall back. A choice must succeed before it becomes
  // the preference. Once up, even a fallback reconnects to that PC alone.
  struct Automatic {
    Clock::time_point deadline;
    std::deque<std::string> remaining;
  };
  struct Choice {
    bool pair;  // Pair or Pair again, rather than Connect
  };
  struct Reconnect {};
  struct Picker {};
  struct OnDevice {};
  std::variant<Automatic, Choice, Reconnect, Picker, OnDevice> intent_ = Picker{};
  bool onDevice() const { return std::holds_alternative<OnDevice>(intent_); }
  LocalRelay local_;
  bool startAfterInstall_ = false;
  std::string selected_;
  std::map<std::string, Target> pairAgain_;
  Browser browser_;
  bool settingsShown_ = false;
  Clock::time_point queryAt_ = Clock::time_point::max();
  Clock::duration queryGap_ = kQueryFirstGap;
  Multi multi_;
  Socket socket_{multi_.handle};
  Request check_{multi_.handle};
  Details details_{multi_.handle};
  Details fresh_{multi_.handle};
  std::optional<RelayLink::Shared::Refresh> refreshing_;

  Request listsGet_{multi_.handle}, subscriptionPost_{multi_.handle};
  Request browsePost_{multi_.handle};
  struct PictureGet {
    Request get;
    ChatPictureAsk ask;
  };
  std::array<PictureGet, RelayLink::kPictures> pictures_{  // of Linked::chat
      PictureGet{Request{multi_.handle, true}, {}}, PictureGet{Request{multi_.handle, true}, {}},
      PictureGet{Request{multi_.handle, true}, {}}};
  RelayBrowse pages_;
  uint64_t posted_ = 0;
  SubscriptionSync sync_;
  // Reading the lists: stale (read when the page shows next; at first),
  // being asked for (when Relay had said `said`), as new as
  // Relay said, or failed (asked again from `again`, while shown).
  struct ListsStale {};
  struct ListsAsked {
    std::optional<uint64_t> said;
  };
  struct ListsFresh {};
  struct ListsFailed {
    Clock::time_point again;
  };
  std::variant<ListsStale, ListsAsked, ListsFresh, ListsFailed> reading_;
  std::optional<uint64_t> said_;  // the lists' revision Relay last said; none: unknown
  std::optional<uint64_t> read_;  // ... and the one of those read
  std::string etag_;
  Target listsOf_;  // rows contain absolute links, even when the revision hasn't changed
  std::shared_ptr<const Directory> lists_;
  Clock::duration retryGap_ = kRetryFirstGap;
  Clock::time_point sendAt_{}, sentAt_{};
  double slept_ = 0;
  RelayStatus status_;
};

void Worker::publish(Link link, const std::string& name) {
  RelayStatus s;
  s.link = link;
  s.name = name;
  if (link == Link::ShowingCode) {
    const auto& l = std::get<Linked>(state_);
    s.codeUntil = l.codeAt + kCodeLife;
    if (l.phase == Linked::Phase::Proof) s.code = RelayStatus::Code::Checking;
    if (l.phase == Linked::Phase::Approval) s.code = RelayStatus::Code::Approval;
  }
  s.selected = selected_;
  local_.fill(s);
  s.onDevice = onDevice();
  s.preferred = store_.preferred();
  s.saveFailed = store_.saveFailed();
  if (link == Link::Connected) {
    s.sync = sync_.state();
    if (s.onDevice) s.sharing = true;
    else if (const auto* p = store_.pairing(selected_)) s.sharing = p->shares();
  }
  const auto found = browser_.found();
  for (const auto& [id, p] : store_.saved()) {
    const bool online = std::any_of(found.begin(), found.end(), [&](const auto& t) { return t.id == id; });
    s.saved.push_back({id, p.name, pairAgain_.count(id) != 0, p.sharing == Pairing::Sharing::Pending, online});
  }
  std::sort(s.saved.begin(), s.saved.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
  for (const Target& t : found)
    if (!store_.pairing(t.id) && t.id != selected_ && t.id != local_.launch().id)
      s.found.push_back({t.id, t.name});
  if (link == Link::Looking) {
    if (const Pairing* p = store_.pairing(selected_)) s.name = p->name;
    s.notFound = Clock::now() - std::get<Looking>(state_).since >= kNotFoundAfter;
  }
  if (link == Link::Refused) s.refusal = std::get<Refused>(state_).message;
  if (s == status_) return;
  status_ = s;
  std::lock_guard lock(s_.mutex);
  s_.status = s;
  ++s_.generation;
}

void Worker::post(RelayLink::Event event) {
  std::lock_guard lock(s_.mutex);
  // A command received on the last locked frame must not run after unlock.
  if (s_.refuse) {
    if (std::holds_alternative<RelayLink::Control>(event)) return;
    if (auto* open = std::get_if<RelayLink::Opened>(&event))
      open->details = deovr::Unplayable{"locked", {}, {}};
  }
  if (s_.events.size() >= RelayLink::Shared::kMaxEvents) s_.events.pop_front();
  s_.events.push_back(std::move(event));
}

void Worker::disconnect() {
  subscriptionPost_.cancel();
  for (PictureGet& p : pictures_) p.get.close();
  sync_ = {};
  socket_.close();
  check_.cancel();
  details_.cancel();
  fresh_.cancel();
  refreshing_.reset();
  clearLists();
  std::lock_guard lock(s_.mutex);
  s_.relayId.clear();
  s_.refresh.reset();
  s_.sources.reset();
  s_.summary.reset();
  s_.navigation.clear();
  s_.played.reset();
  s_.press.reset();
  if (s_.chat) s_.chat->news.answers.push_back({ChatState{ChatState::Link::Waiting, {}}, false, {}, {}});
}

void Worker::select(const std::string& id) {
  disconnect();
  selected_ = id;
  retryGap_ = kRetryFirstGap;
  std::lock_guard lock(s_.mutex);
  ++s_.selection;
  s_.events.clear();
  s_.opening = false;
  s_.report = {};
  s_.chat.reset();
}

void Worker::start(Clock::time_point now) {
  Automatic trial{now + kStartup, {}};
  if (!store_.preferred().empty()) trial.remaining.push_back(store_.preferred());
  for (const auto& [id, pc] : store_.saved())
    if (id != store_.preferred()) trial.remaining.push_back(id);
  intent_ = std::move(trial);
  pairAgain_.clear();
  look(now);
}

void Worker::look(Clock::time_point now) {
  disconnect();
  if (queryAt_ == Clock::time_point::max()) {
    queryAt_ = now;
    queryGap_ = kQueryFirstGap;
  }
  state_ = Looking{now};
  publish(Link::Looking);
}

void Worker::connect(const Target& target, Clock::time_point deadline) {
  if (selected_ != target.id) select(target.id);
  Linked& l = state_.emplace<Linked>();
  l.target = target;
  l.deadline = deadline;
  publish(Link::Connecting, target.name);
  // Check saved credentials without downloading the catalog.
  const Pairing* p = store_.pairing(target.id);
  const auto* choice = std::get_if<Choice>(&intent_);
  const bool pair = !onDevice() && choice && choice->pair;
  if (!onDevice()) {
    if (!p && !pair) return failed(target, Clock::now());
    l.target.pc = std::make_shared<Peer>(target.id, target.address, target.port, pair ? "" : p->pin);
  }
  if (!onDevice() && !pair) {
    check_.ask(l.target, l.target.origin() + "/deovr",
               p->token, kHandshakeTimeout.count(), 0);
  } else {
    l.phase = Linked::Phase::Upgrade;
    socket_.connect(l.target, pair);
  }
}

void Worker::handshake(Linked& l, Clock::time_point now) {
  if (now >= l.deadline) {
    failed(l.target, now);
    return;
  }
  if (l.phase == Linked::Phase::Check) {
    auto a = check_.take();
    if (!a && check_.busy()) return;
    if (a && (a->status == 401 || a->status == 403 || a->result == CURLE_PEER_FAILED_VERIFICATION)) {
      failed(l.target, now, true);
      return;
    }
    if (!a || a->result != CURLE_OK || a->status != 200) {
      failed(l.target, now);
      return;
    }
    l.phase = Linked::Phase::Upgrade;
    socket_.connect(l.target);
  }
  if (l.phase != Linked::Phase::Upgrade) return;
  if (socket_.failed()) {
    failed(l.target, now);
    return;
  }
  if (!socket_.connected()) return;
  l.phase = Linked::Phase::Hello;
  l.heardAt = now;
  l.pingAt = now + kPingEvery;
  if (l.target.pc && l.target.pc->pin.empty()) {
    l.phase = Linked::Phase::Pair;
    if (!socket_.channel(l.candidate, l.binding) || !socket_.send(R"({"type":"pair"})"))
      refuse(std::string(), l.target);
  } else sendHello();
}

void Worker::failed(const Target& target, Clock::time_point now, bool unpaired) {
  if (onDevice()) {
    local_.fail();
    disconnect();
    state_ = Launching{};
    supervise(now);
    return;
  }
  if (unpaired) pairAgain_[target.id] = target;
  else browser_.drop(target);
  if (std::holds_alternative<Automatic>(intent_)) select({});
  else if (unpaired) {
    refuse(std::string(), target);
    return;
  }
  look(now);
}

const std::string* Worker::token(const Linked& l) const {
  if (onDevice()) return &local_.launch().token;
  const auto* pc = store_.pairing(l.target.id);
  return pc ? &pc->token : nullptr;
}

void Worker::sendHello(const std::array<unsigned char, 64>* proof) {
  const Linked& l = std::get<Linked>(state_);
  json hello = {{"type", "hello"},
                {"v", 1},
                {"subscriptions", SubscriptionSync::kVersion},
                {"device", {{"id", store_.device()}, {"name", s_.deviceName}, {"app", VIDEOFRAMEVR_VERSION},
                            {"os", systemName()}}},
                {"decode", {{"codecs", s_.decodes.codecs}, {"via", s_.decodes.hardware ? "hardware" : "software"}}}};
  hello["decode"]["separateAudio"] = true;
  hello["decode"]["tenBit"] = s_.decodes.tenBit;
  hello["decode"]["hdr"] = true;  // PQ and HLG are tone mapped to the display
  if (kStandaloneHeadset) hello["decode"]["maxHeight"] = 4320;
  if (proof) hello["proof"] = *proof;
  else if (const auto* key = token(l)) hello["token"] = *key;
  if (!socket_.send(hello.dump(-1, ' ', false, json::error_handler_t::replace)))
    lose("it closed at once", Clock::now());
}

void Worker::lose(const char* why, Clock::time_point now) {
  const Linked* l = std::get_if<Linked>(&state_);
  if (l && l->connecting()) {
    failed(l->target, now);
    return;
  }
  const bool showingCode = l && l->pairing();
  if (showingCode) {
    refuse(now - l->codeAt >= kCodeLimit - seconds(10) ? std::nullopt : std::optional<std::string>(""), l->target);
    return;
  }
  std::printf("Relay: connection lost (%s)\n", why);
  const std::string name = l ? l->target.name : std::string();
  const bool wasSteady = l && l->phase == Linked::Phase::Up && now - l->upAt >= kSteady;
  disconnect();
  if (wasSteady) retryGap_ = kRetryFirstGap;
  state_ = Waiting{now + retryGap_};
  retryGap_ = std::min<Clock::duration>(retryGap_ * 2, kRetryMostGap);
  publish(Link::WaitingToRetry, name);
}

void Worker::refuse(std::optional<std::string> message, const Target& target) {
  std::printf("Relay: pairing %s\n", message ? "refused" : "not confirmed in two minutes");
  disconnect();
  state_ = Refused{std::move(message), target};
  publish(Link::Refused, std::get<Refused>(state_).target.name);
}

void Worker::retry(Clock::time_point now) {
  if (onDevice()) {
    const auto& launch = local_.launch();
    connect({launch.id, {}, "127.0.0.1", launch.port}, now + kHandshakeTimeout);
    return;
  }
  Target last{selected_, {}, {}};
  if (const auto* p = store_.pairing(selected_)) last = {p->id, p->name, p->address, p->port};
  if (auto it = pairAgain_.find(selected_); it != pairAgain_.end()) last = it->second;
  if (const auto* refused = std::get_if<Refused>(&state_); refused && refused->target.id == selected_)
    last = refused->target;
  if (auto target = browser_.resolve(last)) connect(*target, now + kHandshakeTimeout);
  else look(now);
}

void Worker::takeAsked(Clock::time_point now) {
  std::optional<RelayLink::Shared::Entry> entry;
  std::optional<std::string> forget, chosen, tryAgain, prefer;
  std::optional<RelayLink::Shared::Sharing> sharing;
  bool retrySave, forgetSearches, setup, commit;
  LocalAction local;
  std::optional<RelayInstall::Request> install;
  {
    std::lock_guard lock(s_.mutex);
    setup = s_.setup;
    commit = std::exchange(s_.commitSetup, false);
    chosen = std::exchange(s_.chosen, std::nullopt);
    if (settingsShown_ != s_.settingsShown) {
      settingsShown_ = s_.settingsShown;
      // A lock or a dismissal outside the popup also cancels a pending code.
      if (!settingsShown_ && s_.refuse && std::holds_alternative<Choice>(intent_)) chosen = std::string();
      queryAt_ = now;
      queryGap_ = kQueryFirstGap;
    }
    forget = std::exchange(s_.forget, std::nullopt);
    entry = std::exchange(s_.entry, std::nullopt);
    tryAgain = std::exchange(s_.tryAgain, std::nullopt);
    prefer = std::exchange(s_.prefer, std::nullopt);
    sharing = std::exchange(s_.sharing, std::nullopt);
    retrySave = std::exchange(s_.retrySave, false);
    forgetSearches = std::exchange(s_.forgetSearches, false);
    local = std::exchange(s_.localAction, LocalAction::None);
    install = std::exchange(s_.install, std::nullopt);
  }
  if (entry && !chosen && !forget) {
    auto* l = std::get_if<Linked>(&state_);
    if (l && l->phase == Linked::Phase::Code && entry->until == l->codeAt + kCodeLife &&
        now < entry->until && entry->digits.size() == 6) {
      std::array<unsigned char, 96> request{};
      l->login.reset(relay_pair_start(entry->digits.data(), request.data()));
      l->phase = Linked::Phase::Proof;
      if (!l->login || !socket_.send(std::string(request.begin(), request.end()), CURLWS_BINARY))
        refuse(std::string(), l->target);
      else publish(Link::ShowingCode, l->target.name);
    }
  }
  if (install && !s_.quit) {
    startAfterInstall_ = setup && *install == RelayInstall::Request::Install && !local_.installed();
    local_.install().request(*install);
  }
  if (retrySave || prefer || commit) {
    if (commit) store_.commit();
    if (prefer) store_.prefer(*prefer);
    if (retrySave) store_.retrySave();
    publish(status_.link, status_.name);
  }
  if (forgetSearches) {
    pages_.forgetSearches();
    publishLists();
  }
  if (sharing && (!sharing->allow || (!chosen && !forget && local != LocalAction::Choose))) setSharing(*sharing);
  if (forget && store_.pairing(*forget)) {
    std::printf("Relay: pairing forgotten\n");
    store_.forget(*forget);
    pages_.forget("pc:" + *forget);
    pairAgain_.erase(*forget);
    if (*forget == selected_) chosen = std::string();
    else publish(status_.link, status_.name);
  }
  if (chosen) {
    const auto found = browser_.found();
    if (chosen->empty()) {
      intent_ = Picker{};
      select({});
      look(now);
    } else if ((*chosen != selected_ || status_.link != Link::Connected) &&
               *chosen != local_.launch().id && (store_.pairing(*chosen) ||
               std::any_of(found.begin(), found.end(), [&](const Target& t) { return t.id == *chosen; }))) {
      intent_ = Choice{!store_.pairing(*chosen) || pairAgain_.count(*chosen) != 0};
      select(*chosen);
      retry(now);
    }
  } else if (local != LocalAction::None && !s_.quit) {
    askLocal(local, now);
  } else if (tryAgain && *tryAgain == selected_) {
    retryGap_ = kRetryFirstGap;
    queryAt_ = now;
    queryGap_ = kQueryFirstGap;
    if (std::holds_alternative<Refused>(state_)) {
      intent_ = Choice{true};
      retry(now);
    } else if (std::holds_alternative<Looking>(state_) || std::holds_alternative<Waiting>(state_)) {
      if (!selected_.empty()) retry(now);
      else if (setup) look(now);
      else start(now);
    }
  }
  if (chosen || forget || local != LocalAction::None) {
    std::lock_guard lock(s_.mutex);
    s_.switching = s_.chosen || s_.forget || s_.localAction == LocalAction::Choose ||
                   s_.localAction == LocalAction::Remove;
  }
}

void Worker::askLocal(LocalAction action, Clock::time_point now) {
  if (action == LocalAction::Remove) {
    if (local_.remove()) {
      {
        std::lock_guard lock(s_.mutex);
        s_.removed = true;
      }
      leaveLocal(now);
      pages_.forget("local");
      publish(status_.link, status_.name);
    }
    return;
  }
  if (local_.state() == Local::Hidden || local_.state() == Local::Stopping) return;
  if (action == LocalAction::RetryTools) {
    if (onDevice()) local_.retryTools();
    return;
  }
  if (action == LocalAction::RetrySync) {
    if (onDevice() && status_.link == Link::Connected && sync_.state() != Sync::Sending) {
      sync_.permission(true);
      syncChanged();
    }
    return;
  }
  if (onDevice()) return;
  if (action == LocalAction::Visit) {
    // Opening Relay can interrupt startup discovery, but never a PC choice or an established session.
    if (!std::holds_alternative<Automatic>(intent_) && !std::holds_alternative<Picker>(intent_)) return;
    if (!local_.installed() && !store_.saved().empty()) {
      if (std::holds_alternative<Picker>(intent_)) start(now);
      return;
    }
  }
  if (action == LocalAction::Choose ? !local_.install().activate() : !local_.installed()) return;
  intent_ = OnDevice{};
  select({});
  state_ = Launching{};
  local_.start();
  publish(Link::Connecting);
}

void Worker::leaveLocal(Clock::time_point now) {
  {
    std::lock_guard lock(s_.mutex);
    if (!s_.localIssuer.empty()) {
      s_.expiredIssuer = std::exchange(s_.localIssuer, {});
      s_.expired = true;
    }
    s_.localPlaying = false;
  }
  if (onDevice()) {
    intent_ = Picker{};
    select({});
    look(now);
  }
}

void Worker::supervise(Clock::time_point now) {
  if (local_.state() == Local::Hidden) return;
  bool inUse, demand, locked, canStart;
  RelayInstall::Policy updates;
  RelaySources::Visit visit;
  std::optional<SourcesVisit::Submission> submission;
  {
    std::lock_guard lock(s_.mutex);
    locked = s_.refuse;
    if (!onDevice() || locked || s_.switching) {
      s_.sources.reset();
      s_.summary.reset();
    }
    visit = s_.sources ? s_.sources : s_.summary;
    if (visit) submission = std::exchange(visit->submission, {});
    inUse = s_.localPlaying || s_.setup || (onDevice() && (s_.opening || s_.press ||
            ((s_.listsShown || s_.settingsShown) && !locked)));
    canStart = (!locked || s_.setup) && !s_.switching && !s_.quit;
    demand = onDevice() && canStart;
    updates = s_.quit ? RelayInstall::Policy::Wait : s_.updates;
  }
  local_.install().update(updates);
  local_.update(now, inUse || visit || (onDevice() && details_.get().busy()));
  if (startAfterInstall_ && canStart && !local_.install().busy()) {
    startAfterInstall_ = false;
    if (local_.installed()) {
      // A PC chosen during the download keeps its connection and code.
      if (selected_.empty()) askLocal(LocalAction::Choose, now);
      else local_.start();
    }
  }
  if (auto view = local_.sources(visit, locked, std::move(submission)); visit && view) {
    std::lock_guard lock(s_.mutex);
    if (!visit->submission) visit->view = std::move(view);
  }
  if (std::holds_alternative<Launching>(state_) && !local_.launch().id.empty() &&
      store_.pairing(local_.launch().id)) local_.fail();
  if (local_.state() == Local::Failed && local_.install().rollback() && demand) {
    select({});
    state_ = Launching{};
    local_.start();
    publish(Link::Connecting);
  }
  const auto& launch = local_.launch();
  if (launch.id.empty() && local_.state() != Local::Starting) {
    if (local_.state() == Local::Stopping && onDevice() && status_.link == Link::Connecting) {
      disconnect();
      state_ = Launching{};
    } else if (onDevice() || status_.local == Local::Ready || status_.local == Local::Idle) leaveLocal(now);
  } else if (std::holds_alternative<Launching>(state_) && !launch.id.empty()) {
    {
      std::lock_guard lock(s_.mutex);
      s_.localIssuer = kIssuerPrefix + launch.id;
      s_.removed = false;
    }
    retry(now);
  }
  if (local_.changed(status_)) publish(status_.link, status_.name);
}

// Discovery can run alongside the link while the picker is visible. A
// newly found PC never displaces one the viewer chose.
void Worker::discover(Clock::time_point now) {
  const bool looking = std::holds_alternative<Looking>(state_);
  if (!looking && !settingsShown_ && !std::holds_alternative<Automatic>(intent_)) {
    queryAt_ = Clock::time_point::max();
    if (browser_.fd() >= 0) {
      browser_.close();
      publish(status_.link, status_.name);
    }
    return;
  }
  if (now >= queryAt_) {
    if (settingsShown_ && browser_.expire(now)) publish(status_.link, status_.name);
    if (browser_.open()) browser_.query();
    queryAt_ = now + queryGap_;
    queryGap_ = std::min<Clock::duration>(queryGap_ * 2, settingsShown_ ? seconds(5) : kQueryMostGap);
  }
  if (looking) browse(now);
}

void Worker::browse(Clock::time_point now) {
  if (auto* trial = std::get_if<Automatic>(&intent_)) {
    while (!trial->remaining.empty() && now < trial->deadline) {
      const auto deadline = now + (trial->deadline - now) / static_cast<int>(trial->remaining.size());
      const Pairing* p = store_.pairing(trial->remaining.front());
      trial->remaining.pop_front();
      if (!p) continue;
      if (auto target = browser_.resolve({p->id, p->name, p->address, p->port})) {
        connect(*target, deadline);
        return;
      }
    }
    if (now >= trial->deadline) intent_ = Picker{};
  }
  for (const auto& t : browser_.found()) {
    if (t.id == local_.launch().id) continue;
    const auto* trial = std::get_if<Automatic>(&intent_);
    const auto rejected = pairAgain_.find(t.id);
    if (rejected != pairAgain_.end() && rejected->second.sameAddress(t)) continue;
    if (t.id == selected_ || (trial && store_.pairing(t.id))) {
      connect(t, trial ? trial->deadline : now + kHandshakeTimeout);
      return;
    }
  }
  publish(Link::Looking);
}

void Worker::receive(Linked& l, const std::string& message, Clock::time_point now) {
  if (l.phase == Linked::Phase::Proof) {
    std::array<unsigned char, 64> proof{};
    if (now >= l.codeAt + kCodeLife || message.size() != 320 ||
        !relay_pair_finish(l.login.release(), l.binding.data(), message.data(), proof.data())) {
      refuse(std::string(), l.target);
      return;
    }
    l.phase = Linked::Phase::Approval;
    publish(Link::ShowingCode, l.target.name);
    sendHello(&proof);
    return;
  }
  if (l.connecting() && now >= l.deadline) {
    failed(l.target, now);
    return;
  }
  const json m = json::parse(message, nullptr, false);
  if (!m.is_object()) return;
  const std::string type = text(m, "type");
  const auto relay = m.find("relay");
  const json none = json::object();
  const json& who = relay != m.end() && relay->is_object() ? *relay : none;
  const Pairing* paired = store_.pairing(l.target.id);
  if (type == "pairing" || type == "paired" || type == "ready") {
    const std::string id = text(who, "id");
    if (l.phase == Linked::Phase::Up) return;
    if (id != l.target.id) {
      std::printf("Relay: another PC answered at the last address; looking again\n");
      failed(l.target, now);
      return;
    }
  }
  if (type == "pairing") {
    const auto* choice = std::get_if<Choice>(&intent_);
    if (!choice || !choice->pair || l.phase != Linked::Phase::Pair) {
      failed(l.target, now, true);
      return;
    }
    if (paired) post(RelayLink::PairAgain{});
    l.phase = Linked::Phase::Code;
    l.codeAt = now;
    if (const std::string name = text(who, "name"); !name.empty()) l.target.name = name;
    publish(Link::ShowingCode, l.target.name);
  } else if (type == "paired" || type == "ready") {
    if (!SubscriptionSync::currentProtocol(m)) {
      failed(l.target, now);
      return;
    }
    if (onDevice()) {
      if (type != "ready" || l.phase != Linked::Phase::Hello) {
        failed(l.target, now);
        return;
      }
      local_.install().connected();
    } else if (type == "paired" && l.phase == Linked::Phase::Approval && !text(m, "token").empty()) {
      {
        std::lock_guard lock(s_.mutex);
        if (s_.quit || s_.switching || (s_.refuse && (!s_.setup || !s_.settingsShown))) return;
      }
      Pairing p{l.target.id, text(who, "name"), l.target.address, text(m, "token"), l.target.port, l.candidate};
      l.target.pc = std::make_shared<Peer>(p.id, p.address, p.port, p.pin);
      if (p.name.empty()) p.name = l.target.name;
      // A discovery id alone cannot authorize replaying a previous search.
      if (paired && paired->pin != p.pin) pages_.forget("pc:" + p.id);
      store_.pair(std::move(p));
      std::printf("Relay: paired\n");
    } else if (paired && type == "ready" && l.phase == Linked::Phase::Hello) {
      // Where it is now, and its name, for the next time.
      Pairing p = *paired;
      if (const std::string name = text(who, "name"); !name.empty()) p.name = name;
      p.address = l.target.address;
      p.port = l.target.port;
      store_.pair(std::move(p));
    } else {
      failed(l.target, now);
      return;
    }
    if (!onDevice()) {
      intent_ = Reconnect{};
      pairAgain_.erase(l.target.id);
      paired = store_.pairing(l.target.id);
      l.target.name = paired->name;
      allowMedia(l.target.id, l.target.pc, paired->token);
    }
    l.phase = Linked::Phase::Up;
    l.upAt = now;
    listsSaid(l, revisionOf(m));
    {
      std::lock_guard lock(s_.mutex);
      s_.relayId = l.target.id;
      s_.changed = true;
    }
    sendAt_ = now;
    std::printf("Relay: ready\n");
    sync_.hint(m, onDevice() || paired->shares());
    syncChanged();
  } else if (type == "refused") {
    if (onDevice() || std::holds_alternative<Automatic>(intent_)) failed(l.target, now, true);
    else refuse(l.phase == Linked::Phase::Pair || l.phase == Linked::Phase::Code
                    ? std::string() : text(m, "message"), l.target);
  } else if (l.phase != Linked::Phase::Up) {
    return;
  } else if (type == "subscriptions" && (onDevice() || paired)) {
    sync_.hint(m, onDevice() || paired->shares());
    syncChanged();
  } else if (type == "open") {
    openAsked(l, text(m, "video_url"), text(m, "request"), false);
  } else if (type == "control") {
    RelayLink::Control c;
    if (const auto v = m.find("playerState"); v != m.end() && v->is_number_integer()) {
      const int state = v->get<int>();
      if (state == 0 || state == 1) c.paused = state == 1;
    }
    if (const auto v = m.find("currentTime"); v != m.end() && v->is_number()) {
      const double at = v->get<double>();
      if (std::isfinite(at) && at >= 0) c.time = at;
    }
    if (const auto v = m.find("live"); v != m.end() && v->is_boolean()) c.live = v->get<bool>();
    if (const auto v = m.find("stop"); v != m.end() && v->is_boolean()) c.stop = v->get<bool>();
    if (c.paused || c.time || c.live || c.stop) post(std::move(c));
  } else if (type == "notice") {
    RelayLink::Notice n{text(m, "id"), text(m, "text"), std::nullopt};
    if (const auto v = m.find("seconds"); v != m.end() && v->is_number() && v->get<double>() > 0)
      n.seconds = v->get<double>();
    if (!n.id.empty()) post(std::move(n));
  } else if (type == "lists") {
    if (const std::optional<uint64_t> revision = revisionOf(m)) listsSaid(l, revision);
  } else if (type == "chat") {
    ChatAnswer answer = readChatAnswer(m);
    std::lock_guard lock(s_.mutex);
    if (l.chat && l.chat->id == text(m, "id")) l.chat->news.answers.push_back(std::move(answer));
  }
  // Anything else: not for this version.
}

void Worker::setSharing(const RelayLink::Shared::Sharing& choice) {
  const Pairing* pc = store_.pairing(choice.id);
  if (!pc) return;
  const bool active = selected_ == choice.id && status_.link == Link::Connected;
  if (choice.allow && (!active || (sync_.state() != Sync::Offer && !pc->shares()))) return;
  if (choice.allow && sync_.state() == Sync::Sending) return;
  store_.sharing(choice.id, choice.allow ? Pairing::Sharing::Pending : Pairing::Sharing::Off);
  if (active) {
    sync_.permission(pc->shares());
    syncChanged();
  } else {
    publish(status_.link, status_.name);
  }
}

// A PC can disappear between an edit and its reply. Remember which
// pairing needs another visit even if the player is closed in between.
void Worker::syncChanged() {
  if (sync_.state() != Sync::Sending) subscriptionPost_.cancel();
  const auto* pc = store_.pairing(selected_);
  if (pc && pc->shares() && !store_.saveFailed()) {
    if (sync_.state() == Sync::Pending) store_.sharing(selected_, Pairing::Sharing::Pending);
    if (sync_.state() == Sync::Current) store_.sharing(selected_, Pairing::Sharing::Current);
  }
  publish(Link::Connected, std::get<Linked>(state_).target.name);
}

void Worker::exchange(const Linked& l) {
  if (auto a = subscriptionPost_.take()) {
    sync_.answer(a->result == CURLE_OK ? a->status : 0, a->body);
    syncChanged();
  }
  if (sync_.state() != Sync::Pending || (!onDevice() && store_.saveFailed())) return;
  const auto* pc = store_.pairing(l.target.id);
  if (!onDevice() && (!pc || !pc->shares())) return;
  if (auto body = sync_.request()) {
    const auto url = l.target.origin() + "/vfvr/v1/subscriptions";
    subscriptionPost_.ask(l.target, url, *token(l), 15000, SubscriptionSync::kLimit, {}, &*body);
    if (!subscriptionPost_.busy()) sync_.answer(0, {});
  }
  syncChanged();
}

// A pushed open and a card press replace the previous lookup. Only
// Relay's own origin gets the token.
void Worker::openAsked(const Linked& l, const std::string& url, const std::string& request,
                       bool live, std::optional<uint64_t> press) {
  bool locked, sponsorBlock;
  int streamHeight;
  {
    std::lock_guard lock(s_.mutex);
    locked = s_.refuse;
    sponsorBlock = s_.sponsorBlock && !live;
    streamHeight = s_.streamHeight;
  }
  details_.cancel();
  const std::string origin = l.target.origin() + "/";
  if (locked) {
    post(RelayLink::Opened{request, deovr::Unplayable{"locked", {}, {}}, press});
  } else if (url.rfind(origin, 0) != 0) {
    std::printf("Relay: an open refused (not at Relay's address)\n");
    post(RelayLink::Opened{request, deovr::Unplayable{"failed", {}, {}}, press});
  } else {
    if (const auto* key = token(l)) details_.ask(l.target, url, *key, request, press, sponsorBlock, streamHeight);
  }
}

// A newer press replaces the previous lookup.
void Worker::takePress(const Linked* l) {
  std::optional<RelayLink::Shared::Press> press;
  {
    std::lock_guard lock(s_.mutex);
    press = std::exchange(s_.press, std::nullopt);
  }
  if (!press) return;
  const uint64_t number = press->number;
  if (!l || l->phase != Linked::Phase::Up) {
    post(RelayLink::Opened{{}, deovr::Unplayable{"unreachable", {}, {}}, number});
    return;
  }
  if (!press->recover.empty() && onDevice() && press->recover.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos)
    press->details = "http://" + l->target.address + ":" + std::to_string(l->target.port) +
                     "/deovr/video/" + press->recover;
  openAsked(*l, press->details, {}, press->live, number);
}

void Worker::browsePage(const Linked& l, Clock::time_point now) {
  std::deque<BrowseAction> actions;
  std::optional<RelayLink::Shared::Played> played;
  bool shown;
  {
    std::lock_guard lock(s_.mutex);
    shown = s_.listsShown && !s_.refuse && !s_.switching && !s_.sources;
    actions.swap(s_.navigation);
    played = std::exchange(s_.played, {});
  }
  const auto before = pages_.view();
  for (const auto& action : actions) pages_.act(action);
  if (played) pages_.played(played->source, played->category);
  pages_.shown(shown);
  if (posted_ != pages_.generation()) browsePost_.cancel();
  // Hold an in-flight answer until the directory confirms its scope.
  // A revision alone needn't cancel an unrelated search.
  if (!std::holds_alternative<ListsFresh>(reading_)) {
    if (before != pages_.view()) publishLists();
    return;
  }
  if (auto a = browsePost_.take()) {
    const bool ok = a->result == CURLE_OK && a->status == 200;
    pages_.answer(posted_, ok ? readPage(a->body) : Page{}, now);
  }
  if (const auto* key = token(l)) {
    if (auto body = pages_.request(now)) {
      posted_ = pages_.generation();
      const auto url = l.target.origin() + "/vfvr/v1/browse";
      browsePost_.ask(l.target, url, *key, 50000, kPageBytes, {}, &*body);
      if (!browsePost_.busy()) pages_.answer(posted_, {}, now);
    }
  }
  if (before != pages_.view()) publishLists();
}

void Worker::clearLists() {
  listsOf_ = {};
  listsGet_.cancel();
  browsePost_.cancel();
  pages_.disconnect();
  lists_.reset();
  read_.reset();
  etag_.clear();
  reading_ = ListsStale{};
  publishLists();
}

// What Relay said of its lists' revision (none: it didn't). Lists
// of another PC are dropped; read ones older than said are stale.
void Worker::listsSaid(const Linked& l, std::optional<uint64_t> revision) {
  said_ = revision;
  if (listsOf_.id != l.target.id || listsOf_.address != l.target.address || listsOf_.port != l.target.port) {
    clearLists();
    listsOf_ = l.target;
    return;
  }
  if (!std::holds_alternative<ListsAsked>(reading_)) {
    if (revision && revision == read_) reading_ = ListsFresh{};
    else reading_ = ListsStale{};
    publishLists();
  }
}

void Worker::listsDropped() {
  if (!std::holds_alternative<ListsAsked>(reading_)) return;
  listsGet_.cancel();
  reading_ = ListsStale{};
  publishLists();
}

void Worker::readLists(const Linked& l, Clock::time_point now) {
  bool shown;
  {
    std::lock_guard lock(s_.mutex);
    shown = s_.listsShown && !s_.refuse && !s_.switching;
  }
  if (!shown) {
    listsDropped();
    return;
  }
  const ListsFailed* failed = std::get_if<ListsFailed>(&reading_);
  if (!(std::holds_alternative<ListsStale>(reading_) || (failed && now >= failed->again))) return;
  const auto* key = token(l);
  if (!key) return;
  const std::string url = l.target.origin() + "/deovr?collections=1";
  listsGet_.ask(l.target, url, *key, kListsTimeoutMs, kPageBytes, lists_ ? etag_ : std::string());
  if (listsGet_.busy()) reading_ = ListsAsked{said_};
  else reading_ = ListsFailed{now + kListsAgain};
  publishLists();
}

// The lists' answer, read here (off the frame loop's thread).
void Worker::takeLists(Clock::time_point now) {
  std::optional<Request::Answer> a = listsGet_.take();
  if (!a) return;
  const std::optional<uint64_t> asked = std::get<ListsAsked>(reading_).said;
  std::optional<Directory> read;
  if (a->result == CURLE_OK && a->status == 200) read = readDirectory(a->body);
  if (a->result == CURLE_OK && a->status == 304 && lists_) {
    std::printf("Relay: the lists are unchanged\n");
  } else if (read) {
    read_ = read->revision;
    etag_ = a->etag;
    lists_ = std::make_shared<const Directory>(std::move(*read));
    pages_.connect(onDevice() ? "local" : "pc:" + listsOf_.id, lists_);
    std::printf("Relay: %zu sources read\n", lists_->sources.size());
  } else {
    if (a->result != CURLE_OK)
      std::printf("Relay: the lists didn't come (%s)\n", curl_easy_strerror(a->result));
    else
      std::printf("Relay: the lists were refused (HTTP %ld, or not lists)\n", a->status);
    reading_ = ListsFailed{now + kListsAgain};
    publishLists();
    return;
  }
  // Said to have changed again while they were asked for: stale again.
  // Else they are what was said (a revision said that the answer doesn't
  // carry isn't asked for again and again).
  if (said_ && said_ != asked && said_ != read_) {
    reading_ = ListsStale{};
  } else {
    if (read_) said_ = read_;
    reading_ = ListsFresh{};
  }
  publishLists();
}

void Worker::publishLists() {
  using Reading = RelayLists::Reading;
  const Reading reading = std::holds_alternative<ListsAsked>(reading_)    ? Reading::Reading
                          : std::holds_alternative<ListsFailed>(reading_) ? Reading::Failed
                          : lists_                                        ? Reading::Read
                                                                          : Reading::NotYet;
  std::lock_guard lock(s_.mutex);
  s_.lists = {reading, pages_.view()};
}

// Chat's pictures: what came is read here, and those wanted are asked for.
void Worker::readPictures(const Linked& l) {
  for (size_t i = 0; i < pictures_.size(); ++i) {
    PictureGet& p = pictures_[i];
    if (const auto a = p.get.take()) {
      const bool came = a->result == CURLE_OK && a->status == 200;
      ChatPictureAnswer answer = readChatPicture(p.ask, came ? a->body : "", a->frames, a->step);
      std::lock_guard lock(s_.mutex);
      l.chat->news.pictures.push_back(std::move(answer));
      l.chat->pictures[i].reset();
    }
    if (p.get.busy()) continue;
    std::optional<ChatPictureAsk> wanted;
    {
      std::lock_guard lock(s_.mutex);
      wanted = l.chat->pictures[i];
    }
    if (const auto* key = token(l); key && wanted) {
      p.ask = std::move(*wanted);
      p.get.ask(l.target, l.target.origin() + p.ask.path(), *key, kPictureTimeoutMs, ChatPictures::kMostBytes);
    }
  }
}

void Worker::sendStatus(Linked& l) {
  std::string packet;
  {
    std::lock_guard lock(s_.mutex);
    packet = statusJson(s_.report);
  }
  (void)l;
  if (!socket_.send(packet)) lose("it stopped answering", Clock::now());
}

void Worker::serve(Linked& l, Clock::time_point now) {
  if (l.connecting()) {
    multi_.perform(socket_, {&check_});
    handshake(l, now);
    return;
  }
  if (l.pairing() && now - l.codeAt >= kCodeLimit) {
    refuse(std::nullopt, l.target);
    return;
  }
  if (now - l.heardAt >= kSilence) {
    lose("silent for 30 seconds", now);
    return;
  }
  if (now >= l.pingAt) {
    l.pingAt = now + kPingEvery;
    if (!socket_.send("", CURLWS_PING)) {
      lose("it stopped answering", now);
      return;
    }
  }
  if (l.phase == Linked::Phase::Up) {
    bool open;
    json chat;
    std::optional<RelayLink::Shared::Refresh> refresh;
    {
      std::lock_guard lock(s_.mutex);
      refresh = std::exchange(s_.refresh, std::nullopt);
      if (s_.changed) sendAt_ = std::min(sendAt_, std::max(now, sentAt_ + kChangeGap));
      s_.changed = false;
      open = s_.report.open;
      // Chat is asked for once the status names its video, else that status,
      // sent right after, would end it.
      if (s_.chat != l.chat && (!s_.chat || s_.chat->id == s_.report.id)) {
        l.chat = s_.chat;
        for (PictureGet& p : pictures_) p.get.cancel();
        chat["type"] = "chat";
        if (l.chat) chat["id"] = l.chat->id;
        sendAt_ = now;
      }
    }
    if (!chat.is_null() && !socket_.send(chat.dump())) {
      lose("it stopped answering", now);
      return;
    }
    if (now >= sendAt_) {
      sendStatus(l);
      if (!std::holds_alternative<Linked>(state_)) return;
      sentAt_ = now;
      // Once a second while a video is open; else on changes alone.
      sendAt_ = open ? now + kSendEvery : Clock::time_point::max();
    }
    // Keep a renewal independent of a new card or a push from the PC.
    if (refresh) {
      fresh_.cancel();
      refreshing_.reset();
      if (const auto* key = token(l)) {
        const auto url = l.target.origin() + "/deovr/video/" + refresh->item + "?fresh=1";
        fresh_.ask(l.target, url, *key, {}, {}, false);
        if (fresh_.get().busy()) refreshing_ = std::move(refresh);
      }
    }
    multi_.perform(socket_, {&details_.get(), &listsGet_, &fresh_.get(), &subscriptionPost_, &browsePost_,
                             &pictures_[0].get, &pictures_[1].get, &pictures_[2].get});
    if (refreshing_) {
      if (auto answer = fresh_.take(kIssuerPrefix + l.target.id, s_.decodes.codecs)) {
        auto* video = std::get_if<OpenRequest>(&answer->details);
        const bool same = video && !video->live && video->key && video->key->id == refreshing_->item;
        // A single remaining source with sound can come as just a path.
        if (same && !video->qualities)
          video->qualities = std::make_shared<StreamQualities>(StreamQualities{{StreamSource{video->path}}});
        refreshing_->reply.set_value(same ? video->qualities : nullptr);
        refreshing_.reset();
      }
    }

    if (!store_.held()) exchange(l);
    if (std::optional<RelayLink::Opened> o = details_.take(kIssuerPrefix + l.target.id, s_.decodes.codecs))
      post(std::move(*o));
    takeLists(now);
    readLists(l, now);
    browsePage(l, now);
    if (l.chat) readPictures(l);
  }
}

Clock::time_point Worker::nextWake(Clock::time_point now) const {
  Clock::time_point next = now + kWakeCheck;
  if (const Looking* l = std::get_if<Looking>(&state_)) {
    if (const auto* trial = std::get_if<Automatic>(&intent_); trial && !trial->remaining.empty()) return now;
    if (now - l->since < kNotFoundAfter) next = std::min(next, l->since + kNotFoundAfter);
  } else if (const Linked* l = std::get_if<Linked>(&state_)) {
    if (l->connecting()) return std::min(l->deadline, queryAt_);
    next = std::max(now, std::min({l->pingAt, l->heardAt + kSilence}));
    if (l->pairing()) next = std::min(next, l->codeAt + kCodeLimit);
    if (l->phase == Linked::Phase::Up && sendAt_ != Clock::time_point::max()) next = std::min(next, sendAt_);
    if (const ListsFailed* f = std::get_if<ListsFailed>(&reading_); f && l->phase == Linked::Phase::Up) {
      std::lock_guard lock(s_.mutex);
      if (s_.listsShown && !s_.refuse && !s_.switching) next = std::min(next, std::max(now, f->again));
    }
  } else if (const Waiting* w = std::get_if<Waiting>(&state_)) {
    next = std::min(next, w->retryAt);
  } else {
    next = Clock::time_point::max();  // Refused: until asked
  }
  if (std::holds_alternative<ListsFresh>(reading_)) next = std::min(next, pages_.nextWake());
  return std::min(next, queryAt_);
}

void Worker::run() {
  slept_ = slept();
  if (s_.autoConnect) start(Clock::now());
  else look(Clock::now());
  std::vector<std::string> messages;
  while (!s_.quit) {
    Clock::time_point now = Clock::now();
    takeAsked(now);
    supervise(now);
    takePress(std::get_if<Linked>(&state_));
    // After a sleep: the connection proved at once, the next try made now.
    if (const double asleep = slept(); asleep - slept_ > 3) {
      slept_ = asleep;
      std::printf("Relay: the system slept; checking the connection\n");
      if (Linked* l = std::get_if<Linked>(&state_)) {
        l->pingAt = now;
        l->heardAt = std::min(l->heardAt, now - kSilence + kAfterWake);
      } else if (Waiting* w = std::get_if<Waiting>(&state_)) {
        w->retryAt = now;
        retryGap_ = kRetryFirstGap;
      }
      queryAt_ = now;
      queryGap_ = kQueryFirstGap;
    }
    if (std::holds_alternative<Waiting>(state_) && now >= std::get<Waiting>(state_).retryAt) retry(now);
    discover(now);
    if (Linked* l = std::get_if<Linked>(&state_)) serve(*l, now);
    if (s_.quit) break;

    now = Clock::now();
    const Clock::time_point next = std::min(nextWake(now), local_.nextWake());
    const int timeout = next == Clock::time_point::max()
                            ? -1
                            : static_cast<int>(std::clamp<int64_t>(
                                  std::chrono::duration_cast<milliseconds>(next - now).count() + 1, 0, 60000));
    curl_waitfd fds[4] = {};
    unsigned count = 0;
    fds[count++] = {s_.wake, CURL_WAIT_POLLIN, 0};
    if (browser_.fd() >= 0)
      fds[count++] = {browser_.fd(), CURL_WAIT_POLLIN, 0};
    if (local_.fd() >= 0)
      fds[count++] = {local_.fd(), CURL_WAIT_POLLIN, 0};
    const bool linked = std::holds_alternative<Linked>(state_) && socket_.connected();
    if (linked)
      fds[count++] = {socket_.fd(),
                      static_cast<short>(CURL_WAIT_POLLIN | (socket_.waitingToSend() ? CURL_WAIT_POLLOUT : 0)), 0};
    curl_multi_poll(multi_.handle, fds, count, timeout < 0 ? 60000 : timeout, nullptr);
    if (fds[0].revents) {
      uint64_t n;
      if (::read(s_.wake, &n, sizeof n) < 0) {
        // Nothing to take: another read had it.
      }
    }
    if (s_.quit) break;
    now = Clock::now();
    if (count > 1 && fds[1].fd == browser_.fd() && fds[1].revents && browser_.read()) {
      publish(status_.link, status_.name);
      // A new address can arrive while the saved one is still timing out.
      if (Linked* l = std::get_if<Linked>(&state_); l && l->connecting() && !onDevice()) {
        auto target = browser_.resolve(l->target);
        if (!target || !target->sameAddress(l->target)) {
          if (target) {
            disconnect();
            connect(*target, l->deadline);
          } else failed(l->target, now);
          continue;
        }
      }
    }
    if (linked && fds[count - 1].revents) {
      if ((fds[count - 1].revents & CURL_WAIT_POLLOUT) && !socket_.flush()) {
        lose("it stopped reading", now);
        continue;
      }
      messages.clear();
      bool heard = false;
      const bool open = socket_.read(messages, heard);
      Linked* l = std::get_if<Linked>(&state_);
      if (l && heard) l->heardAt = now;
      for (const std::string& m : messages) {
        l = std::get_if<Linked>(&state_);
        if (!l) break;
        receive(*l, m, now);
      }
      if (!open && std::holds_alternative<Linked>(state_)) lose("it closed", now);
    }
  }
  // Don't lose a last Stop sharing or Forget when the app closes.
  takeAsked(Clock::now());
  if (store_.held()) store_.discard();
  else pages_.save();
  subscriptionPost_.cancel();
  socket_.close();
  details_.cancel();
  listsGet_.cancel();
  browser_.close();
}

}  // namespace

void runWorker(RelayLink::Shared& shared) { Worker(shared).run(); }

}  // namespace relay
