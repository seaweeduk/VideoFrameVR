#include "relay_worker.h"

#include "app_dirs.h"
#include "file_util.h"
#include "mdns.h"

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

constexpr const char* kService = "_videoframevr._tcp.local";
constexpr auto kQueryFirstGap = seconds(1);   // between the first two queries, doubling each time
constexpr auto kQueryMostGap = seconds(60);
constexpr auto kGather = milliseconds(1500);  // answers awaited after the first, before choosing
constexpr auto kNotFoundAfter = seconds(20);  // looking this long: the setting says what to check
constexpr auto kConnectTimeout = milliseconds(3000);
constexpr auto kHandshakeTimeout = milliseconds(6000);
constexpr auto kPingEvery = seconds(10);
constexpr auto kSilence = seconds(30);        // a connection heard nothing from this long is dead
constexpr auto kAfterWake = seconds(5);       // ... after a sleep, a ping must be answered in this
constexpr auto kCodeLimit = seconds(125);     // Relay's two minutes, and a little
constexpr auto kRetryFirstGap = seconds(1);
constexpr auto kRetryMostGap = seconds(30);
constexpr auto kSteady = seconds(30);         // connected this long: the next retry is quick again
constexpr auto kSendEvery = milliseconds(1000);
constexpr auto kChangeGap = milliseconds(100);  // as the DeoVR remote's
constexpr auto kWakeCheck = seconds(5);       // a sleep noticed this soon while not connected
constexpr long kDetailsTimeoutMs = 30000;     // Relay finds the stream while asked
constexpr size_t kMaxMessage = 1 << 20;
constexpr size_t kMaxDetails = 4 << 20;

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

// --- Pairings, kept in relay.json, readable only by the user ---

struct Pairing {
  std::string id, name, address, token;
  int port = 0;
};

// Only the worker uses this. It is joined before the next one starts, so a
// quick off/on keeps even changes still waiting on the config writer.
class Store {
 public:
  static Store& get() {
    static Store store;
    return store;
  }
  const std::string& device() const { return device_; }
  const std::string& selected() const { return selected_; }
  const std::map<std::string, Pairing>& saved() const { return saved_; }
  const Pairing* pairing(const std::string& id) const {
    const auto it = saved_.find(id);
    return it == saved_.end() ? nullptr : &it->second;
  }
  void select(const std::string& id) {
    if (selected_ == id || !pairing(id)) return;
    selected_ = id;
    save();
  }
  void pair(Pairing p) {
    // An endpoint can be reassigned. Don't try another PC's pairing there
    // on the next switch; rediscover that PC by id instead.
    for (auto& [id, other] : saved_)
      if (id != p.id && other.address == p.address && other.port == p.port) other.address.clear();
    selected_ = p.id;
    saved_[selected_] = std::move(p);
    save();
  }
  void forget(const std::string& id) {
    if (!saved_.erase(id)) return;
    if (id == selected_) selected_.clear();
    save();
  }

 private:
  void read(const json& c) {
    Pairing p{text(c, "id"), text(c, "name"), text(c, "address"), text(c, "token")};
    if (const auto port = c.find("port"); port != c.end() && port->is_number_integer())
      p.port = port->get<int>();
    if (!p.id.empty() && !p.token.empty()) saved_[p.id] = std::move(p);
  }
  Store() {
    std::ifstream in(file());
    const json j = json::parse(in, nullptr, false);
    if (j.is_object()) {
      device_ = text(j, "device");
      if (const auto pcs = j.find("relays"); pcs != j.end() && pcs->is_array()) {
        for (const auto& pc : *pcs) read(pc);
        if (const auto id = text(j, "selected"); pairing(id)) selected_ = id;
      } else if (const auto pc = j.find("relay"); pc != j.end() && pc->is_object()) {
        read(*pc);  // single-PC file, upgraded on the next change
        if (!saved_.empty()) selected_ = saved_.begin()->first;
      }
    }
    if (device_.size() < 16) {
      std::random_device random;
      char hex[33];
      for (int i = 0; i < 4; ++i) std::snprintf(hex + 8 * i, 9, "%08x", static_cast<unsigned>(random()));
      device_ = hex;
      save();
    }
  }
  static std::filesystem::path file() { return configDir() / "relay.json"; }
  void save() {
    json j = {{"device", device_}, {"selected", selected_}, {"relays", json::array()}};
    for (const auto& [id, p] : saved_)
      j["relays"].push_back({{"id", id}, {"name", p.name}, {"address", p.address},
                             {"port", p.port}, {"token", p.token}});
    queueConfigWork([contents = j.dump(2, ' ', false, json::error_handler_t::replace), path = file()] {
      const auto dir = path.parent_path();
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      if (!ec && chmod(dir.c_str(), 0700) == 0) replaceFile(path, contents, true);
    });
  }
  std::string device_, selected_;
  std::map<std::string, Pairing> saved_;
};

// --- Finding it: DNS-SD over mDNS ---

struct Target {
  std::string id, name, address;
  int port = 0;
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
      if (i.id.empty() || !i.port || a == addresses_.end()) continue;
      if (std::any_of(out.begin(), out.end(), [&](const Target& t) { return t.id == i.id; })) continue;
      out.push_back({i.id, i.name, a->second, i.port});
    }
    std::sort(out.begin(), out.end(), [](const Target& a, const Target& b) { return a.name < b.name; });
    return out;
  }
  // One that couldn't be connected to: heard of again before it is tried again.
  void drop(const std::string& id) {
    for (auto it = instances_.begin(); it != instances_.end();)
      it = it->second.id == id ? instances_.erase(it) : std::next(it);
  }

 private:
  struct Instance {
    std::string full, name, target, id;
    int port = 0;
  };
  int fd_ = -1;
  std::map<std::string, Instance> instances_;    // by the instance's name, lower case
  std::map<std::string, std::string> addresses_;  // a host's private IPv4 address
};

// --- The connection: a WebSocket by libcurl's connect-only API ---

class Socket {
 public:
  ~Socket() { close(); }
  bool connected() const { return curl_ != nullptr; }
  int fd() const { return fd_; }
  bool waitingToSend() const { return !out_.empty(); }
  // Connects and upgrades; false if it couldn't (or the worker quits).
  bool connect(const Target& t, const std::atomic<bool>& quit) {
    close();
    curl_ = curl_easy_init();
    if (!curl_) return false;
    const std::string url = "ws://" + t.address + ":" + std::to_string(t.port) + "/vfvr/v1/link";
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(kConnectTimeout.count()));
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(kHandshakeTimeout.count()));
    curl_easy_setopt(curl_, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl_, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl_, CURLOPT_XFERINFODATA, &quit);
    curl_easy_setopt(curl_, CURLOPT_XFERINFOFUNCTION,
                     +[](void* quit, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
                       return static_cast<const std::atomic<bool>*>(quit)->load() ? 1 : 0;
                     });
    const CURLcode result = curl_easy_perform(curl_);
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (result == CURLE_OK) curl_easy_getinfo(curl_, CURLINFO_ACTIVESOCKET, &socket);
    if (result != CURLE_OK || socket == CURL_SOCKET_BAD) {
      if (result != CURLE_ABORTED_BY_CALLBACK)
        std::printf("Relay: can't connect (%s)\n", curl_easy_strerror(result));
      close();
      return false;
    }
    fd_ = static_cast<int>(socket);
    return true;
  }
  void close() {
    if (curl_) curl_easy_cleanup(curl_);
    curl_ = nullptr;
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
  struct Frame {
    std::string payload;
    unsigned flags;
    size_t at;
  };
  CURL* curl_ = nullptr;
  int fd_ = -1;
  std::string message_;  // a message arriving in parts
  std::deque<Frame> out_;
};

// --- A video's details, asked of Relay while the link goes on ---

size_t collect(char* data, size_t size, size_t count, void* body) {
  auto* out = static_cast<std::string*>(body);
  if (out->size() + size * count > kMaxDetails) return 0;
  out->append(data, size * count);
  return size * count;
}

class Details {
 public:
  Details() : multi_(curl_multi_init()) {}
  ~Details() {
    cancel();
    if (multi_) curl_multi_cleanup(multi_);
  }
  CURLM* multi() const { return multi_; }
  bool busy() const { return easy_ != nullptr; }
  void cancel() {
    if (!easy_) return;
    curl_multi_remove_handle(multi_, easy_);
    curl_easy_cleanup(easy_);
    curl_slist_free_all(headers_);
    easy_ = nullptr;
    headers_ = nullptr;
  }
  void ask(const std::string& url, const std::string& token, std::string request) {
    cancel();
    easy_ = curl_easy_init();
    if (!easy_) return;
    body_.clear();
    request_ = std::move(request);
    headers_ = curl_slist_append(nullptr, ("Authorization: Bearer " + token).c_str());
    headers_ = curl_slist_append(headers_, "Accept: application/json");
    curl_easy_setopt(easy_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy_, CURLOPT_HTTPHEADER, headers_);
    curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy_, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(kConnectTimeout.count()));
    curl_easy_setopt(easy_, CURLOPT_TIMEOUT_MS, kDetailsTimeoutMs);
    curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(easy_, CURLOPT_WRITEDATA, &body_);
    curl_multi_add_handle(multi_, easy_);
  }
  // The answer once it has come: its request, and the details or why not.
  std::optional<RelayLink::Opened> take(const std::string& issuer, const std::vector<std::string>& codecs) {
    if (!easy_) return std::nullopt;
    int running = 0, left = 0;
    curl_multi_perform(multi_, &running);
    CURLcode result = CURLE_OK;
    bool done = false;
    while (CURLMsg* msg = curl_multi_info_read(multi_, &left))
      if (msg->msg == CURLMSG_DONE && msg->easy_handle == easy_) {
        done = true;
        result = msg->data.result;
      }
    if (!done) return std::nullopt;
    long code = 0;
    curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &code);
    RelayLink::Opened o;
    o.request = std::move(request_);
    if (result != CURLE_OK) {
      std::printf("Relay: the video's details didn't come (%s)\n", curl_easy_strerror(result));
      o.details = deovr::Unplayable{"unreachable", {}, {}};
    } else if (code != 200) {
      std::printf("Relay: the video's details were refused (HTTP %ld)\n", code);
      o.details = deovr::Unplayable{"refused", {}, {}};
    } else {
      o.details = deovr::readDetails(body_, issuer, codecs);
    }
    cancel();
    return o;
  }

 private:
  CURLM* multi_;
  CURL* easy_ = nullptr;
  curl_slist* headers_ = nullptr;
  std::string body_, request_;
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
    std::optional<Clock::time_point> chooseAt;  // answers gathered until then
  };
  // Connected, from the hello on: waiting for the answer, showing the code,
  // or up.
  struct Linked {
    enum class Phase { Hello, Code, Up } phase = Phase::Hello;
    Target target;
    std::string code;
    Clock::time_point codeAt, upAt, heardAt, pingAt;
  };
  struct Waiting {
    Clock::time_point retryAt;
  };
  struct Refused {
    std::optional<std::string> message;
    Target target;
  };
  std::variant<Looking, Linked, Waiting, Refused> state_;

  // Transitions.
  void disconnect();
  void select(const std::string& id, Clock::time_point now);
  void look(Clock::time_point now);
  void connect(const Target& target, Clock::time_point now);
  void lose(const char* why, Clock::time_point now);  // the connection: waiting to retry
  void refuse(std::optional<std::string> message, const Target& target);
  void retry(Clock::time_point now);

  void publish(Link link, const std::string& name = {}, const std::string& code = {});
  void post(RelayLink::Event event);
  void takeAsked(Clock::time_point now);
  void discover(Clock::time_point now);
  void browse(Clock::time_point now);
  void serve(Linked& l, Clock::time_point now);
  void receive(Linked& l, const std::string& message, Clock::time_point now);
  void sendHello();
  void sendStatus(Linked& l);
  Clock::time_point nextWake(Clock::time_point now) const;

  RelayLink::Shared& s_;
  Store& store_ = Store::get();
  // A new PC becomes the startup choice only after pairing succeeds.
  std::string selected_ = store_.selected();
  bool autoPair_ = store_.saved().empty();
  Browser browser_;
  bool settingsShown_ = false;
  Clock::time_point queryAt_ = Clock::time_point::max();
  Clock::duration queryGap_ = kQueryFirstGap;
  Socket socket_;
  Details details_;
  Clock::duration retryGap_ = kRetryFirstGap;
  Clock::time_point sendAt_{}, sentAt_{};
  double slept_ = 0;
  RelayStatus status_;
};

void Worker::publish(Link link, const std::string& name, const std::string& code) {
  RelayStatus s;
  s.link = link;
  s.name = name;
  s.code = code;
  s.selected = selected_;
  for (const auto& [id, p] : store_.saved()) s.saved.push_back({id, p.name});
  std::sort(s.saved.begin(), s.saved.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
  for (const Target& t : browser_.found())
    if (!store_.pairing(t.id) && t.id != selected_) s.found.push_back({t.id, t.name});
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
  if (s_.events.size() >= RelayLink::Shared::kMaxEvents) s_.events.pop_front();
  s_.events.push_back(std::move(event));
}

void Worker::disconnect() {
  socket_.close();
  details_.cancel();
  std::lock_guard lock(s_.mutex);
  s_.relayId.clear();
}

void Worker::select(const std::string& id, Clock::time_point now) {
  const auto found = browser_.found();
  const auto pc = std::find_if(found.begin(), found.end(), [&](const Target& t) { return t.id == id; });
  if (!id.empty() && !store_.pairing(id) && pc == found.end()) return;
  disconnect();
  selected_ = id;
  autoPair_ = false;
  store_.select(id);
  retryGap_ = kRetryFirstGap;
  {
    std::lock_guard lock(s_.mutex);
    ++s_.selection;
    s_.events.clear();
    s_.report = {};
  }
  if (pc != found.end()) connect(*pc, now);
  else retry(now);
}

void Worker::look(Clock::time_point now) {
  disconnect();
  queryAt_ = now;
  queryGap_ = kQueryFirstGap;
  state_ = Looking{now, std::nullopt};
  publish(Link::Looking);
}

void Worker::connect(const Target& target, Clock::time_point now) {
  publish(Link::Connecting, target.name);
  if (!socket_.connect(target, s_.quit)) {
    if (s_.quit) return;
    browser_.drop(target.id);
    // A paired one's last address that didn't answer: found again by its id.
    look(Clock::now());
    return;
  }
  std::printf("Relay: connected, port %d\n", target.port);
  now = Clock::now();
  Linked l;
  l.target = target;
  l.heardAt = now;
  l.pingAt = now + kPingEvery;
  state_ = std::move(l);
  sendHello();
}

void Worker::sendHello() {
  const Linked& l = std::get<Linked>(state_);
  json hello = {{"type", "hello"},
                {"v", 1},
                {"device", {{"id", store_.device()}, {"name", s_.deviceName}, {"app", VIDEOFRAMEVR_VERSION},
                            {"os", systemName()}}},
                {"decode", {{"codecs", s_.decodes.codecs}, {"via", s_.decodes.hardware ? "hardware" : "software"}}}};
  // The token only to the PC it was made by (or its last address).
  if (const Pairing* p = store_.pairing(l.target.id)) hello["token"] = p->token;
  if (!socket_.send(hello.dump(-1, ' ', false, json::error_handler_t::replace)))
    lose("it closed at once", Clock::now());
}

void Worker::lose(const char* why, Clock::time_point now) {
  const Linked* l = std::get_if<Linked>(&state_);
  const bool showingCode = l && l->phase == Linked::Phase::Code;
  // Relay closes a pairing after two minutes.
  if (showingCode && now - l->codeAt >= kCodeLimit - seconds(10)) {
    refuse(std::nullopt, l->target);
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
  const Pairing* paired = store_.pairing(selected_);
  if (paired && paired->port > 0 && privateAddress(paired->address)) {
    for (const Target& t : browser_.found())
      if (t.address == paired->address && t.port == paired->port && t.id != paired->id) {
        look(now);
        return;
      }
    connect({paired->id, paired->name, paired->address, paired->port}, now);
  } else look(now);
}

void Worker::takeAsked(Clock::time_point now) {
  bool tryAgain;
  std::optional<std::string> forget, chosen;
  {
    std::lock_guard lock(s_.mutex);
    if (settingsShown_ != s_.settingsShown) {
      settingsShown_ = s_.settingsShown;
      queryAt_ = now;
      queryGap_ = kQueryFirstGap;
    }
    forget = std::exchange(s_.forget, std::nullopt);
    tryAgain = std::exchange(s_.tryAgain, false);
    chosen = std::exchange(s_.chosen, std::nullopt);
  }
  if (forget && store_.pairing(*forget)) {
    std::printf("Relay: pairing forgotten\n");
    store_.forget(*forget);
    if (*forget == selected_) select({}, now);
    else publish(status_.link, status_.name, status_.code);
  }
  if (chosen && !chosen->empty() && *chosen != selected_) {
    select(*chosen, now);
    return;
  }
  if (tryAgain && std::holds_alternative<Refused>(state_)) {
    const Target target = std::get<Refused>(state_).target;
    retryGap_ = kRetryFirstGap;
    if (target.address.empty()) look(now);
    else connect(target, now);
    return;
  }
}

// Discovery can run alongside the link while the picker is visible. A
// newly found PC never displaces one the viewer chose.
void Worker::discover(Clock::time_point now) {
  const bool looking = std::holds_alternative<Looking>(state_);
  if (!looking && !settingsShown_) {
    queryAt_ = Clock::time_point::max();
    if (browser_.fd() >= 0) {
      browser_.close();
      publish(status_.link, status_.name, status_.code);
    }
    return;
  }
  if (now >= queryAt_) {
    if (browser_.open()) browser_.query();
    queryAt_ = now + queryGap_;
    queryGap_ = std::min<Clock::duration>(queryGap_ * 2, kQueryMostGap);
  }
  if (looking) browse(now);
}

void Worker::browse(Clock::time_point now) {
  Looking& l = std::get<Looking>(state_);
  const std::vector<Target> found = browser_.found();
  if (!selected_.empty()) {
    for (const Target& t : found)
      if (t.id == selected_) {
        connect(t, now);
        return;
      }
  } else if (autoPair_ && !found.empty()) {
    if (!l.chooseAt) l.chooseAt = now + kGather;
    if (found.size() == 1 && now >= *l.chooseAt) {
      select(found.front().id, now);
      return;
    }
    if (found.size() > 1) autoPair_ = false;
  }
  publish(Link::Looking);
}

void Worker::receive(Linked& l, const std::string& message, Clock::time_point now) {
  const json m = json::parse(message, nullptr, false);
  if (!m.is_object()) return;
  const std::string type = text(m, "type");
  const auto relay = m.find("relay");
  const json none = json::object();
  const json& who = relay != m.end() && relay->is_object() ? *relay : none;
  const Pairing* paired = store_.pairing(l.target.id);
  if (type == "pairing" || type == "paired" || type == "ready") {
    const std::string id = text(who, "id");
    if (!id.empty() && id != l.target.id) {
      std::printf("Relay: another PC answered at the last address; looking again\n");
      browser_.drop(l.target.id);
      look(now);
      return;
    }
  }
  if (type == "pairing") {
    if (paired && l.phase == Linked::Phase::Hello) post(RelayLink::PairAgain{});
    l.phase = Linked::Phase::Code;
    l.code = text(m, "code");
    l.codeAt = now;
    if (const std::string name = text(who, "name"); !name.empty()) l.target.name = name;
    std::printf("Relay: showing the pairing code\n");
    publish(Link::ShowingCode, l.target.name, l.code);
  } else if (type == "paired" || type == "ready") {
    if (type == "paired" && !text(m, "token").empty()) {
      Pairing p{l.target.id, text(who, "name"), l.target.address, text(m, "token"), l.target.port};
      if (p.name.empty()) p.name = l.target.name;
      store_.pair(std::move(p));
      std::printf("Relay: paired\n");
    } else if (paired && type == "ready") {
      // Where it is now, and its name, for the next time.
      Pairing p = *paired;
      if (const std::string name = text(who, "name"); !name.empty()) p.name = name;
      p.address = l.target.address;
      p.port = l.target.port;
      if (p.name != paired->name || p.address != paired->address || p.port != paired->port) store_.pair(std::move(p));
    } else {
      return;
    }
    l.target.name = store_.pairing(l.target.id)->name;
    l.phase = Linked::Phase::Up;
    l.upAt = now;
    {
      std::lock_guard lock(s_.mutex);
      s_.relayId = l.target.id;
      s_.changed = true;
    }
    sendAt_ = now;
    std::printf("Relay: ready\n");
    publish(Link::Connected, l.target.name);
  } else if (type == "refused") {
    refuse(text(m, "message"), l.target);
  } else if (l.phase != Linked::Phase::Up) {
    return;
  } else if (type == "open") {
    const std::string url = text(m, "video_url"), request = text(m, "request");
    bool locked;
    {
      std::lock_guard lock(s_.mutex);
      locked = s_.refuse;
    }
    // The token goes only to Relay's own address.
    const std::string own = "http://" + l.target.address + ":" + std::to_string(l.target.port) + "/";
    if (locked) {
      details_.cancel();
      post(RelayLink::Opened{request, deovr::Unplayable{"locked", {}, {}}});
    } else if (url.rfind(own, 0) != 0) {
      std::printf("Relay: an open refused (not at Relay's address)\n");
      post(RelayLink::Opened{request, deovr::Unplayable{"failed", {}, {}}});
    } else {
      if (paired) details_.ask(url, paired->token, request);
    }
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
  }
  // lists (A5's), and anything else: not for this version.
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
  if (l.phase == Linked::Phase::Code && now - l.codeAt >= kCodeLimit) {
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
    {
      std::lock_guard lock(s_.mutex);
      if (s_.changed) sendAt_ = std::min(sendAt_, std::max(now, sentAt_ + kChangeGap));
      s_.changed = false;
      open = s_.report.open;
    }
    if (now >= sendAt_) {
      sendStatus(l);
      if (!std::holds_alternative<Linked>(state_)) return;
      sentAt_ = now;
      // Once a second while a video is open; else on changes alone.
      sendAt_ = open ? now + kSendEvery : Clock::time_point::max();
    }
    if (std::optional<RelayLink::Opened> o = details_.take(kIssuerPrefix + l.target.id, s_.decodes.codecs))
      post(std::move(*o));
  }
}

Clock::time_point Worker::nextWake(Clock::time_point now) const {
  Clock::time_point next = now + kWakeCheck;
  if (const Looking* l = std::get_if<Looking>(&state_)) {
    if (l->chooseAt && *l->chooseAt > now) next = std::min(next, *l->chooseAt);
    if (now - l->since < kNotFoundAfter) next = std::min(next, l->since + kNotFoundAfter);
  } else if (const Linked* l = std::get_if<Linked>(&state_)) {
    next = std::max(now, std::min({l->pingAt, l->heardAt + kSilence}));
    if (l->phase == Linked::Phase::Code) next = std::min(next, l->codeAt + kCodeLimit);
    if (l->phase == Linked::Phase::Up && sendAt_ != Clock::time_point::max()) next = std::min(next, sendAt_);
  } else if (const Waiting* w = std::get_if<Waiting>(&state_)) {
    next = std::min(next, w->retryAt);
  } else {
    next = Clock::time_point::max();  // Refused: until asked
  }
  return std::min(next, queryAt_);
}

void Worker::run() {
  slept_ = slept();
  retry(Clock::now());
  std::vector<std::string> messages;
  while (!s_.quit) {
    Clock::time_point now = Clock::now();
    takeAsked(now);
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
    const Clock::time_point next = nextWake(now);
    const int timeout = next == Clock::time_point::max()
                            ? -1
                            : static_cast<int>(std::clamp<int64_t>(
                                  std::chrono::duration_cast<milliseconds>(next - now).count() + 1, 0, 60000));
    curl_waitfd fds[3] = {};
    unsigned count = 0;
    fds[count++] = {s_.wake, CURL_WAIT_POLLIN, 0};
    if (browser_.fd() >= 0)
      fds[count++] = {browser_.fd(), CURL_WAIT_POLLIN, 0};
    const bool linked = std::holds_alternative<Linked>(state_) && socket_.connected();
    if (linked)
      fds[count++] = {socket_.fd(),
                      static_cast<short>(CURL_WAIT_POLLIN | (socket_.waitingToSend() ? CURL_WAIT_POLLOUT : 0)), 0};
    curl_multi_poll(details_.multi(), fds, count, timeout < 0 ? 60000 : timeout, nullptr);
    if (fds[0].revents) {
      uint64_t n;
      if (::read(s_.wake, &n, sizeof n) < 0) {
        // Nothing to take: another read had it.
      }
    }
    if (s_.quit) break;
    now = Clock::now();
    if (count > 1 && fds[1].fd == browser_.fd() && fds[1].revents && browser_.read())
      publish(status_.link, status_.name, status_.code);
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
  socket_.close();
  details_.cancel();
  browser_.close();
}

}  // namespace

void runWorker(RelayLink::Shared& shared) { Worker(shared).run(); }

}  // namespace relay
