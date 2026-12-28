// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_stream.h"

#include "location.h"
#include "media_server.h"
#include "movietv_source.h"
#include "range_fingerprint.h"
#include "read_ahead.h"
#include "stream_health.h"

#include <curl/curl.h>
#include <mpv/stream_cb.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::string_view kScheme = "stashscene://";

struct Server {
  int number = 0;
  uint64_t hash = 0;  // of address.server, for downloads' sources
  const MediaServer* kind = nullptr;
  StashAddress address;
  std::string apiKey;
  ServerLink link() const { return {address, apiKey}; }
  curl_slist* keyHeader() const { return kind ? kind->authorized(nullptr, apiKey) : nullptr; }
};

// What a locator (stashscene://<server>/<scene>[.<file>]/<name>) or a
// source (stash:<hash>/<scene>[.<file>]/<name>) names.
struct Named {
  int number = 0;               // a locator's server
  unsigned long long hash = 0;  // a source's
  long long scene = 0, file = 0;
};
bool locatorNamed(std::string_view location, Named& named) {
  return std::sscanf(std::string(location).c_str(), "stashscene://%d/%lld.%lld", &named.number,
                     &named.scene, &named.file) >= 2;
}
bool sourceNamed(std::string_view source, Named& named) {
  return std::sscanf(std::string(source).c_str(), "stash:%16llx/%lld.%lld", &named.hash,
                     &named.scene, &named.file) >= 2;
}
// "<scene>" or, with the file's id on the server, "<scene>.<file>".
std::string sceneAndFile(long long scene, long long file) {
  return std::to_string(scene) + (file ? "." + std::to_string(file) : std::string());
}
std::mutex servedMutex;
Server served;
std::map<std::string, int> serverNumbers;  // each server's in this run
std::unordered_map<int64_t, FileFingerprint> knownFiles;  // the served server's
// Playback streams being opened: seek previews start no request meanwhile
// (as SMB's background jobs wait for playback's opens).
std::atomic<int> opening{0};

struct Stream : ReadAhead {
  const char* name = "";  // the server's kind, for the log
  std::shared_ptr<MovieTvSource> movie;
  std::string ifRange;  // MovieTv downloads only, never playback
  int64_t mtime = 0;
  StashAddress address;
  std::string path;
  curl_slist* headers = nullptr;  // the key's
  uint64_t length = 0;
  uint64_t chunk = ReadAhead::kBlock;  // playback's (a download's larger)
  bool background = false;
  std::mutex mutex;
  std::condition_variable cv;
  std::atomic<bool> cancelled{false};
  bool stopped() const { return cancelled || (movie && !movie->active()); }
  // Under the mutex. Failed for good, as an HTTP error, or as the file
  // answered whole (changed since If-Range's date). While lostSince is set,
  // a connection dropped or the server erred, and requests go again from
  // where they stopped.
  enum class Failure { Http, SourceChanged, Denied };
  std::optional<Failure> failure;
  // A successful sibling can clear lostSince, but mustn't undo a server's
  // limit. Only a MovieTv download can switch to one request at a time.
  struct Backoff {
    Clock::time_point retryAt{};
    bool serial = false;
  };
  std::optional<Backoff> backoff;
  bool failed() const { return failure.has_value(); }
  void fail(Failure why, long status) {
    failure = why;
    std::fprintf(stderr, "%s stream: failed (HTTP %ld)\n", name, status);
  }
  ~Stream() { curl_slist_free_all(headers); }
};

// Every stream's requests run on one thread in one curl multi: a range
// request per block, on connections kept alive between them.
class Service {
 public:
  ~Service() {
    { std::lock_guard lock(mutex_); stop_ = true; }
    wake();
    worker_.join();
    curl_multi_cleanup(multi_);
  }
  void add(std::shared_ptr<Stream> s) {
    { std::lock_guard lock(mutex_); added_.push_back(std::move(s)); }
    wake();
  }
  void wake() { curl_multi_wakeup(multi_); }

 private:
  struct Transfer {
    CURL* curl;
    std::shared_ptr<Stream> stream;
    ReadAhead::Block* block;
    DownloadRange range{};
    uint64_t from;
    int hops = 0;

    bool matches() const {
      return range.from == from && range.to == block->offset + block->bytes.size() - 1 &&
             range.total == stream->length &&
             (stream->ifRange.empty() || range.matches(stream->ifRange, stream->mtime));
    }
  };
  CURLM* multi_ = curl_multi_init();
  std::mutex mutex_;
  std::vector<std::shared_ptr<Stream>> added_, streams_;
  bool stop_ = false;
  std::map<CURL*, Transfer> transfers_;
  std::vector<CURL*> idle_;
  std::thread worker_{[this] { run(); }};

  static size_t write(char* data, size_t size, size_t count, void* opaque) {
    auto& t = *static_cast<Transfer*>(opaque);
    auto& b = *t.block;
    const size_t n = size * count;
    long status = 0;
    curl_easy_getinfo(t.curl, CURLINFO_RESPONSE_CODE, &status);
    if (t.stream->stopped()) return 0;
    if (t.stream->movie && t.stream->ifRange.empty() && status >= 300 && status < 400) return n;
    if (status != 206 || n > b.bytes.size() - b.filled) return 0;
    if (t.stream->movie && b.offset + b.filled == t.from && !t.matches()) return 0;
    memcpy(b.bytes.data() + b.filled, data, n);  // readers wait for done
    b.filled += n;
    // mpv sees completed blocks in bursts. Count bytes here as they
    // arrive, on the single service thread, excluding preview readers.
    if (t.stream->movie && !t.stream->background) {
      if (auto& bytes = t.stream->movie->received)
        bytes->store(bytes->load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    }
    return n;
  }
  void start(const std::shared_ptr<Stream>& s, ReadAhead::Block& b) {
    CURL* curl = idle_.empty() ? curl_easy_init() : idle_.back();
    if (!idle_.empty()) idle_.pop_back();
    if (!curl) return;
    curl_easy_reset(curl);  // keeps its connection
    auto& t = transfers_[curl] = {curl, s, &b, {}, b.offset + b.filled};
    if (s->movie) {
      if (!s->movie->request->start(curl)) {
        transfers_.erase(curl);
        idle_.push_back(curl);
        s->fail(Stream::Failure::Http, 0);
        return;
      }
      if (s->ifRange.empty()) {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HttpRange::header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, static_cast<HttpRange*>(&t.range));
      } else {
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, DownloadRange::header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &t.range);
      }
    } else {
      stashSetUp(curl, s->address);
      curl_easy_setopt(curl, CURLOPT_URL, (s->address.base() + s->path).c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, s->headers);
    }
    const std::string range = std::to_string(t.from) + "-" +
                              std::to_string(b.offset + b.bytes.size() - 1);
    curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 5L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    b.pending = true;
    curl_multi_add_handle(multi_, curl);
  }
  void finish(CURL* curl, CURLcode code) {
    const auto it = transfers_.find(curl);
    auto& active = it->second;
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_multi_remove_handle(multi_, curl);
    auto& s = *active.stream;
    if (s.movie && !s.stopped()) {
      if (status == 401) s.movie->refuse();  // outside the stream lock, once across all readers
      if (s.ifRange.empty() && code == CURLE_OK && s.movie->request->redirect(curl, status, active.hops)) {
        ++active.hops;
        if (curl_multi_add_handle(multi_, curl) == CURLM_OK) return;
      }
    }
    const Transfer t = active;
    transfers_.erase(it);
    idle_.push_back(curl);
    auto& b = *t.block;
    std::lock_guard lock(s.mutex);
    b.pending = false;
    if (s.stopped() || s.failed()) {
      s.cv.notify_all();
      return;
    }
    const auto now = Clock::now();
    const bool download = !s.ifRange.empty();
    if (download && (status == 402 || status == 403)) {
      s.fail(Stream::Failure::Denied, status);
    } else if (download && (status == 416 || status == 412 ||
               (status == 206 && (!t.matches() || (b.filled == b.bytes.size() && code != CURLE_OK))))) {
      s.fail(Stream::Failure::SourceChanged, status);
    } else if (s.movie && status == 206 && (code == CURLE_WRITE_ERROR ||
        (code == CURLE_OK && b.filled != b.bytes.size()))) {
      s.fail(Stream::Failure::SourceChanged, status);
    } else if (status == 206 && b.filled == b.bytes.size()) {
      b.done = true;
      s.lostSince.reset();
    } else if (download && (status == 503 || status == 509)) {
      // A busy server may accept a single range. Leave a second refusal
      // or a bandwidth limit to the Offline queue's longer server wait.
      if (status == 509 || (s.backoff && s.backoff->serial))
        s.fail(Stream::Failure::Http, status);
      else
        s.backoff = Stream::Backoff{now + std::chrono::seconds(1), true};
    } else if (status == 206 || status == 0 || status >= 500) {
      // A dropped connection or a server error: again from where it stopped.
      if (s.lostSince) {
        if (s.givesUp()) s.fail(Stream::Failure::Http, status);
      } else {
        s.lostSince = now;
        std::fprintf(stderr, "%s stream: %s (HTTP %ld), reconnecting\n", s.name,
                     curl_easy_strerror(code), status);
      }
      if (!s.backoff) s.backoff.emplace();
      s.backoff->retryAt = std::max(s.backoff->retryAt, now + s.retryPause());
    } else {
      s.fail(status == 200 ? Stream::Failure::SourceChanged : Stream::Failure::Http, status);
    }
    s.cv.notify_all();
  }
  void run() {
    for (;;) {
      {
        std::lock_guard lock(mutex_);
        if (stop_) break;
        for (auto& s : added_) streams_.push_back(std::move(s));
        added_.clear();
      }
      auto over = [](Stream& s) {
        std::lock_guard lock(s.mutex);
        return s.stopped() || s.failed();
      };
      for (auto it = transfers_.begin(); it != transfers_.end();) {
        if (!over(*it->second.stream)) { ++it; continue; }
        curl_multi_remove_handle(multi_, it->first);
        idle_.push_back(it->first);
        it = transfers_.erase(it);
      }
      streams_.erase(std::remove_if(streams_.begin(), streams_.end(),
                                    [&](auto& s) { return over(*s); }), streams_.end());
      const auto now = Clock::now();
      long timeout = streams_.empty() ? 60000 : 1000;
      for (auto& s : streams_) {
        std::lock_guard lock(s->mutex);
        if (s->stopped()) continue;
        if (!s->background) {
          if (s->windows.empty()) s->seek(s->position);
          s->retire();
          s->queue(s->chunk, s->length);
        } else if (opening) {
          continue;
        }
        if (s->backoff) {
          if (now < s->backoff->retryAt) {
            timeout = std::min<long>(timeout, std::chrono::duration_cast<std::chrono::milliseconds>(
                                                  s->backoff->retryAt - now).count() + 1);
            continue;
          }
          if (s->backoff->serial) {
            // Drain any request already in flight, even one past the gap.
            // This reader never seeks: unfinished blocks are in file order.
            if (std::any_of(s->blocks.begin(), s->blocks.end(), [](const auto& b) { return b.pending; })) continue;
            auto next = std::find_if(s->blocks.begin(), s->blocks.end(), [](const auto& b) { return !b.done; });
            if (next != s->blocks.end() && !s->stopped()) start(s, *next);
            continue;
          }
          s->backoff.reset();
        }
        for (auto& b : s->blocks)
          if (!b.pending && !b.done && !s->stopped() && !s->failed()) start(s, b);
      }
      int running = 0, left = 0;
      curl_multi_perform(multi_, &running);
      bool finished = false;
      while (CURLMsg* m = curl_multi_info_read(multi_, &left)) {
        if (m->msg != CURLMSG_DONE) continue;
        finish(m->easy_handle, m->data.result);
        finished = true;
      }
      if (!finished) curl_multi_poll(multi_, nullptr, 0, timeout, nullptr);
    }
    for (auto& [curl, t] : transfers_) {
      curl_multi_remove_handle(multi_, curl);
      curl_easy_cleanup(curl);
    }
    for (CURL* curl : idle_) curl_easy_cleanup(curl);
  }
};
Service& service() {
  static Service s;
  return s;
}

int backgroundReader, fileReader;  // seek previews', FFmpeg's (thumbnails)
struct MpvStream {
  std::shared_ptr<Stream> stream;
  StreamHealth* health;
  std::function<bool()> interrupted;

  bool ready();
};
bool setUpScene(const char* uri, const std::shared_ptr<Stream>& s) {
  Named named;
  if (!locatorNamed(uri, named)) return false;
  Server server;
  {
    std::lock_guard lock(servedMutex);
    server = served;
  }
  if (!server.number || server.number != named.number) return false;
  s->name = server.kind->name();
  s->address = server.address;
  s->path = server.kind->streamPath(named.scene, named.file);
  s->headers = server.keyHeader();
  return true;
}

// mpv installs cancellation after open and its seek to zero. Only the
// reader probes the length, before handing the stream to the service.
bool MpvStream::ready() {
  auto& s = *stream;
  if (s.length) return true;
  auto stopped = [&] { return s.stopped() || (interrupted && interrupted()); };
  if (s.failed() || stopped()) return false;
  CURL* curl = curl_easy_init();
  if (!curl) return false;
  CURLM* multi = curl_multi_init();
  HttpRange range;
  std::string bytes;
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, s.headers);
  curl_easy_setopt(curl, CURLOPT_RANGE, "0-0");
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HttpRange::header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &range);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, server_http::append<16384>);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
  auto perform = [&](CURL* c) {
    // A whole file in answer to a range is a final refusal. Don't wait
    // for its body or try another port.
    long status = 0;
    const auto code = stashTransfer(multi, c, [&] {
      curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
      return status == 200 || stopped();
    });
    return status == 200 ? CURLE_OK : code;
  };
  if (!s.background) ++opening;
  const auto reply = stashPerform(curl, s.address, s.path, [&] { range = {}; bytes.clear(); }, false, perform);
  if (!s.background) --opening;
  curl_easy_cleanup(curl);
  if (multi) curl_multi_cleanup(multi);
  if (stopped()) return false;
  if (reply.code != CURLE_OK || reply.status != 206 || bytes.size() != 1 ||
      range.from || range.to || !range.total || range.total > INT64_MAX) {
    s.fail(Stream::Failure::Http, reply.status);
    if (health && !s.cancelled) health->failed = true;
    return false;
  }
  s.length = range.total;
  service().add(stream);
  return true;
}

int openMpv(void* data, char* uri, mpv_stream_cb_info* info) {
  auto s = std::make_shared<Stream>();
  s->background = data == &backgroundReader || data == &fileReader;
  s->playback = !s->background;
  // Seek previews' requests are as asked; FFmpeg's half a block at least:
  // fewer round trips, about as many bytes as SMB's (measured).
  if (s->background) s->chunk = data == &fileReader ? ReadAhead::kBlock / 2 : 0;
  if (isMovieTvItem(uri)) {
    s->movie = movieTvSource(uri);
    if (!s->movie) return MPV_ERROR_LOADING_FAILED;
    s->name = "Media server";
    s->length = s->movie->length;
    service().add(s);
  } else if (!setUpScene(uri, s)) {
    return MPV_ERROR_LOADING_FAILED;
  }
  auto* p = new MpvStream{s, s->background ? nullptr : static_cast<StreamHealth*>(data), {}};
  if (p->health) p->health->failed = false;
  info->cookie = p;
  info->read_fn = [](void* cookie, char* out, uint64_t count) -> int64_t {
    auto& p = *static_cast<MpvStream*>(cookie);
    if (!p.ready()) return -1;
    auto& s = *p.stream;
    std::unique_lock lock(s.mutex);
    // As SMB's: FFmpeg's whole grown buffer at a time would read on past
    // where a file whose audio is stored apart jumps away.
    if (!s.background) count = std::min<uint64_t>(count, 128 * 1024);
    while (!s.stopped() && !s.failed()) {
      if (p.interrupted && p.interrupted()) return -1;
      if (s.position >= s.length) return 0;
      if (const size_t n = s.take(out, count)) {
        if (p.health) p.health->reconnecting = false;
        const bool wake = !s.background && s.wantsBlocks(s.length);
        lock.unlock();
        if (wake) service().wake();  // it has a block to ask for
        return n;
      }
      // Seek previews and FFmpeg: one request at a time, for the block asked for.
      if (s.background && std::none_of(s.blocks.begin(), s.blocks.end(), [&](auto& b) {
            return !b.done && s.position >= b.offset && s.position < b.offset + b.bytes.size();
          })) {
        s.blocks.remove_if([](auto& b) { return !b.pending; });
        const uint64_t size =
            std::min({std::max(count, s.chunk), ReadAhead::kBlock, s.length - s.position});
        s.blocks.push_back({&s, s.generation, 0, s.position, std::vector<uint8_t>(size)});
        service().wake();
      }
      if (p.health) p.health->reconnecting = s.lostSince.has_value();
      s.cv.wait_for(lock, std::chrono::milliseconds(50));
    }
    if (p.health) p.health->reconnecting = false;
    if (p.health && !s.cancelled && (s.failed() ||
        (s.movie && s.movie->state == MovieTvSource::State::Refused))) p.health->failed = true;
    return -1;
  };
  info->seek_fn = [](void* cookie, int64_t offset) -> int64_t {
    auto& p = *static_cast<MpvStream*>(cookie);
    if (offset > 0 && !p.ready()) return -1;
    auto& s = *p.stream;
    std::lock_guard lock(s.mutex);
    if (offset < 0 || s.stopped() || s.failed()) return -1;
    if (uint64_t(offset) != s.position) {
      if (s.background) s.position = offset;
      else s.seek(offset);
      service().wake();
    }
    return offset;
  };
  info->size_fn = [](void* cookie) -> int64_t {
    auto& p = *static_cast<MpvStream*>(cookie);
    return p.ready() ? static_cast<int64_t>(p.stream->length) : -1;
  };
  info->cancel_fn = [](void* cookie) {
    auto& s = *static_cast<MpvStream*>(cookie)->stream;
    s.cancelled = true;
    s.cv.notify_all();
    service().wake();
  };
  info->close_fn = [](void* cookie) {
    auto* p = static_cast<MpvStream*>(cookie);
    p->stream->cancelled = true;
    service().wake();
    delete p;  // the service drops its requests and the stream
  };
  return 0;
}
}  // namespace

void stashServe(ServerKind kind, const std::string& url, const std::string& apiKey,
                bool unverified) {
  std::lock_guard lock(servedMutex);
  knownFiles.clear();
  if (url.empty()) {
    served = Server();
    return;
  }
  const StashAddress address(url, unverified);
  // By kind too: another kind at the same address has other scenes under
  // its numbers, which no locator or saved source of this one's may reach.
  const std::string identity = serverIdentity(kind, address.server);
  int& number = serverNumbers[identity];
  if (!number) number = static_cast<int>(serverNumbers.size());
  uint64_t hash = 14695981039346656037ull;  // FNV-1a, as StashOutbox's
  for (const unsigned char c : identity) hash = (hash ^ c) * 1099511628211ull;
  served = {number, hash, &mediaServer(kind), address, apiKey};
}

std::string stashSceneLocator(int64_t id, std::string_view fileName, int64_t file) {
  std::lock_guard lock(servedMutex);
  if (!served.number) return {};
  return std::string(kScheme) + std::to_string(served.number) + "/" + sceneAndFile(id, file) +
         "/" + std::string(fileName);
}

bool isStashScene(std::string_view location) { return location.substr(0, kScheme.size()) == kScheme; }

int64_t stashSceneId(std::string_view location) {
  Named named;
  if (!isStashScene(location) || !locatorNamed(location, named)) return 0;
  std::lock_guard lock(servedMutex);
  return served.number && served.number == named.number ? named.scene : 0;
}

void stashKnowFiles(std::unordered_map<int64_t, FileFingerprint> files) {
  std::lock_guard lock(servedMutex);
  knownFiles = std::move(files);
}

FileFingerprint stashSceneFile(std::string_view location) {
  const int64_t id = stashSceneId(location);
  std::lock_guard lock(servedMutex);
  const auto it = knownFiles.find(id);
  return id && it != knownFiles.end() ? it->second : FileFingerprint();
}

void addServerStreams(mpv_handle* mpv, bool background, StreamHealth* health) {
  void* data = background ? static_cast<void*>(&backgroundReader) : health;
  mpv_stream_cb_add_ro(mpv, "stashscene", data, openMpv);
  mpv_stream_cb_add_ro(mpv, "movietvitem", data, openMpv);
}

bool openServerStream(const std::string& locator, mpv_stream_cb_info& info, std::function<bool()> interrupted) {
  std::string uri = locator;
  if (openMpv(&fileReader, uri.data(), &info) != 0) return false;
  static_cast<MpvStream*>(info.cookie)->interrupted = std::move(interrupted);
  return true;
}

namespace {
constexpr std::string_view kSource = "stash:";

// The server served now and the scene (and file) a source names on it;
// false if the source is another server's.
bool servedFor(std::string_view source, Server& server, Named& named) {
  if (!sourceNamed(source, named)) return false;
  std::lock_guard lock(servedMutex);
  server = served;
  return server.number && server.hash == named.hash;
}

}  // namespace

std::string stashSource(std::string_view locator) {
  Named named;
  if (!isStashScene(locator) || !locatorNamed(locator, named)) return {};
  const size_t slash = locator.find('/', locator.find('/', kScheme.size()) + 1);
  const std::string_view name = slash == std::string_view::npos ? "" : locator.substr(slash + 1);
  std::lock_guard lock(servedMutex);
  if (!served.number || served.number != named.number) return {};
  char hash[17];
  std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(served.hash));
  return std::string(kSource) + hash + "/" + sceneAndFile(named.scene, named.file) + "/" +
         std::string(name);
}

bool isStashSource(std::string_view source) { return source.substr(0, kSource.size()) == kSource; }

std::string stashSourceLocator(std::string_view source) {
  Server server;
  Named named;
  if (!servedFor(source, server, named)) return {};
  return stashSceneLocator(named.scene, source.substr(source.find_last_of('/') + 1), named.file);
}

FileFingerprint stashFingerprint(const std::string& source, bool& gone) {
  gone = false;
  Server server;
  Named named;
  if (!servedFor(source, server, named)) return {};
  CURL* curl = curl_easy_init();
  if (!curl) return {};
  curl_slist* headers = server.keyHeader();
  const std::string path = server.kind->streamPath(named.scene, named.file);
  const RangeAnswer answer = rangeFingerprint(curl, headers, [&](CURL* c, const std::function<void()>& restart) {
    const StashReply r = stashPerform(c, server.address, path, restart, false);
    return r.code == CURLE_OK ? r.status : 0;
  }, false);
  // Gone: no such file, or (a server that answers for one it doesn't have)
  // an answer without a byte in it.
  gone = answer.firstStatus == 404 || (answer.firstStatus == 200 && answer.firstEmpty);
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  return answer.print;
}

bool stashAnswers() {
  Server server;
  {
    std::lock_guard lock(servedMutex);
    server = served;
  }
  return !server.number || server.kind->answers(server.link());
}

namespace {
// The server served now and the scene a locator or a source names on it;
// false if it is another server's.
bool sceneAt(std::string_view location, Server& server, Named& named) {
  if (isStashSource(location)) return servedFor(location, server, named);
  if (!locatorNamed(location, named)) return false;
  std::lock_guard lock(servedMutex);
  server = served;
  return server.number && server.number == named.number;
}
}  // namespace

std::vector<StashCaption> stashCaptions(std::string_view location) {
  Server server;
  Named named;
  if (!sceneAt(location, server, named)) return {};
  return server.kind->captions(server.link(), named.scene);
}

std::string stashFunscript(std::string_view location) {
  Server server;
  Named named;
  if (!sceneAt(location, server, named)) return {};
  return server.kind->funscript(server.link(), named.scene);
}

struct StashReader::Impl {
  std::shared_ptr<Stream> stream;
};

std::unique_ptr<StashReader> StashReader::open(const std::string& source, uint64_t offset,
                                               const FileFingerprint& file) {
  Server server;
  Named named;
  if (!servedFor(source, server, named)) return nullptr;
  auto s = std::make_shared<Stream>();
  s->name = server.kind->name();
  s->address = server.address;
  s->path = server.kind->streamPath(named.scene, named.file);
  s->headers = server.keyHeader();
  if (file.mtime > 0) s->headers = curl_slist_append(s->headers, ("If-Range: " + httpDate(file.mtime)).c_str());
  s->length = file.size;
  s->position = offset;
  s->chunk = 4 * ReadAhead::kBlock;
  std::unique_ptr<StashReader> reader(new StashReader);
  reader->impl_ = std::make_unique<Impl>();
  reader->impl_->stream = s;
  service().add(s);
  return reader;
}

std::unique_ptr<StashReader> StashReader::open(const MovieTvFile& file, uint64_t offset,
                                               const MovieTvFingerprint& fingerprint) {
  const auto& print = fingerprint.print;
  if (!print.size || print.size > INT64_MAX || offset > print.size || print.oshash.empty() ||
      fingerprint.ifRange.empty()) return {};
  auto at = file.at;
  at.headers.push_back("If-Range: " + fingerprint.ifRange);
  auto movie = std::make_shared<MovieTvSource>();
  movie->request = server_http::FileRequest::make(at, file.path, file.unverifiedHost);
  if (!movie->request) return {};
  movie->onRefused = file.onRefused;
  auto s = std::make_shared<Stream>();
  s->name = "Media server";
  s->movie = std::move(movie);
  s->ifRange = fingerprint.ifRange;
  s->mtime = print.mtime;
  s->length = print.size;
  s->position = offset;
  s->chunk = 4 * ReadAhead::kBlock;
  std::unique_ptr<StashReader> reader(new StashReader);
  reader->impl_ = std::make_unique<Impl>();
  reader->impl_->stream = s;
  service().add(s);
  return reader;
}

StashReader::~StashReader() { cancel(); }

int64_t StashReader::read(void* out, uint64_t count) {
  auto& s = *impl_->stream;
  std::unique_lock lock(s.mutex);
  while (!s.stopped() && !s.failed()) {
    if (s.position >= s.length) return 0;
    if (const size_t n = s.take(out, count)) {
      lock.unlock();
      service().wake();
      return n;
    }
    s.cv.wait_for(lock, std::chrono::milliseconds(50));
  }
  return -1;
}

void StashReader::cancel() {
  auto& s = *impl_->stream;
  s.cancelled = true;
  s.cv.notify_all();
  service().wake();
}

bool StashReader::changed() const {
  auto& s = *impl_->stream;
  std::lock_guard lock(s.mutex);
  return s.failure == Stream::Failure::SourceChanged;
}

bool StashReader::denied() const {
  auto& s = *impl_->stream;
  std::lock_guard lock(s.mutex);
  return s.failure == Stream::Failure::Denied;
}
