// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_media.h"
#include "relay_transport.h"
#include "stream_health.h"

#include <mpv/client.h>
#include <mpv/stream_cb.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>

namespace relay {
namespace {
struct Access {
  std::shared_ptr<const Peer> pc;
  std::string token;
  std::atomic<bool> forgotten{false};
};

// Playback can outlive a control link or a switch to another PC. Only
// authenticated origins enter this table, never provider or playlist URLs.
std::mutex mutex;
std::map<std::string, std::shared_ptr<Access>> accessById;

std::shared_ptr<Access> lookup(const std::string& url) {
  if (!served(url)) return {};
  std::lock_guard lock(mutex);
  const auto found = accessById.find(url.substr(8, 32));
  if (found == accessById.end() || url.rfind("https://" + found->second->pc->authority + "/media/", 0)) return {};
  return found->second;
}

// mpv pulls from one authenticated response. Keep only the current chunk
// and pause libcurl when the demuxer stops reading. A seek reopens at a
// byte offset. A live feed has no seek callback.
class Stream {
 public:
  Stream(std::string url, std::shared_ptr<Access> access, std::function<bool()> interrupted)
      : url_(std::move(url)), access_(std::move(access)), interrupted_(std::move(interrupted)) {}
  ~Stream() {
    close();
    if (multi_) curl_multi_cleanup(multi_);
  }
  StreamHealth* health = nullptr;

  bool live() const {
    const auto name = url_.rfind('/');
    return name != std::string::npos && url_.compare(name, url_.find('?') - name, "/live") == 0 &&
           url_.find("/media/file.") == std::string::npos;
  }
  bool start(int64_t offset) {
    close();
    refused_ = false;
    {
      std::lock_guard lock(mutex);
      if (!multi_ || access_->forgotten || cancelled_) return false;
      peer_ = access_->pc;
    }
    curl_ = curl_easy_init();
    if (!curl_ || !peer_->configure(curl_)) return false;
    if (curl_easy_setopt(curl_, CURLOPT_URL, url_.c_str()) != CURLE_OK ||
        curl_easy_setopt(curl_, CURLOPT_HTTPAUTH, static_cast<long>(CURLAUTH_BEARER)) != CURLE_OK ||
        curl_easy_setopt(curl_, CURLOPT_XOAUTH2_BEARER, access_->token.c_str()) != CURLE_OK) return false;
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(curl_, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl_, CURLOPT_LOW_SPEED_TIME, live() ? 300L : 30L);
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, this);
    if (offset) curl_easy_setopt(curl_, CURLOPT_RANGE, (std::to_string(offset) + "-").c_str());
    if (curl_multi_add_handle(multi_, curl_) != CURLM_OK) return false;
    position_ = offset;
    state_ = Reading;
    if (!fill(offset ? 206 : 200)) return false;
    curl_off_t length = -1;
    curl_easy_getinfo(curl_, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
    if (size_ < 0) size_ = length;
    refused_ = length != size_ - offset;
    return !refused_;
  }

  int64_t size() {
    if (state_ == Unopened && !ready()) return -1;
    return size_;
  }
  int64_t seek(int64_t offset) {
    // mpv tests seekability before installing its cancellation callback.
    if (!offset && state_ == Unopened) return stopped() ? -1 : 0;
    if (offset < 0 || stopped() || offset > size()) return -1;
    if (offset == size_) {
      close();
      state_ = End;
      position_ = offset;
    } else if (offset != position_ && !start(offset) && !reconnect(offset)) {
      close();
      return -1;
    }
    return position_;
  }

  int64_t read(char* data, size_t count) {
    if (!ready()) return -1;
    while (!fill()) {
      if (state_ == End) return 0;
      // A live feed goes on from now. Only a transport stream can.
      if ((live() && !transportStream_) || !reconnect(live() ? 0 : position_)) return -1;
    }
    if (!position_) transportStream_ = buffer_[at_] == 0x47;
    const auto n = std::min(count, buffer_.size() - at_);
    std::memcpy(data, buffer_.data() + at_, n);
    at_ += n;
    position_ += n;
    return static_cast<int64_t>(n);
  }
  void cancel() {
    cancelled_ = true;
    if (multi_) curl_multi_wakeup(multi_);
  }

 private:
  std::string url_, buffer_;
  std::shared_ptr<Access> access_;
  std::shared_ptr<const Peer> peer_;
  std::function<bool()> interrupted_;
  CURLM* multi_ = curl_multi_init();
  CURL* curl_ = nullptr;
  enum State { Unopened, Reading, Paused, End, Failed } state_ = Unopened;
  size_t at_ = 0;
  int64_t position_ = 0, size_ = -1;
  bool refused_ = false;  // the server answered, but not with what was asked for
  bool transportStream_ = false;
  std::atomic<bool> cancelled_{false};

  bool stopped() const { return cancelled_ || access_->forgotten || (interrupted_ && interrupted_()); }
  bool ready() {
    if (stopped()) return false;
    if (state_ == Unopened && !start(0)) {
      long status = 0;
      if (curl_) curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &status);
      if (live() && status == 404) {  // off air: a stream with nothing in it
        close();
        state_ = End;
        return true;
      }
      close();
      if (health && !stopped()) health->failed = true;
    }
    return state_ != Failed;
  }
  // The player says when to give up (StreamHealth), by closing the stream.
  bool reconnect(int64_t offset) {
    using Clock = std::chrono::steady_clock;
    if (!health) return false;
    const auto lost = Clock::now();
    bool back = false;
    while (!back && !refused_ && !stopped()) {
      health->reconnecting = true;
      const auto gone = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lost);
      curl_multi_poll(multi_, nullptr, 0, static_cast<int>(std::clamp<int64_t>(gone.count() / 8, 250, 2000)), nullptr);
      back = start(offset);
    }
    health->reconnecting = false;
    return back;
  }
  void close() {
    if (curl_) {
      curl_multi_remove_handle(multi_, curl_);
      curl_easy_cleanup(curl_);
      curl_ = nullptr;
    }
    buffer_.clear();
    at_ = 0;
    state_ = Failed;
  }
  static size_t collect(char* bytes, size_t size, size_t n, void* data) {
    auto& s = *static_cast<Stream*>(data);
    if (s.buffer_.size() >= 256 * 1024) {
      s.state_ = Paused;
      return CURL_WRITEFUNC_PAUSE;
    }
    s.buffer_.append(bytes, n * size);
    return n * size;
  }
  bool fill(long expected = 0) {
    if (at_ < buffer_.size()) return true;
    buffer_.clear();
    at_ = 0;
    if (state_ == Paused) {
      state_ = Reading;
      if (curl_easy_pause(curl_, CURLPAUSE_CONT) != CURLE_OK) return false;
    }
    while (buffer_.empty() && state_ == Reading && !stopped()) {
      int active = 0;
      if (curl_multi_perform(multi_, &active) != CURLM_OK) return false;
      if (expected) {
        long status = 0;
        curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &status);
        if (status != expected && (status >= 200 || !buffer_.empty())) {
          refused_ = true;
          return false;
        }
      }
      if (!active) {
        int left = 0;
        CURLMsg* result = curl_multi_info_read(multi_, &left);
        state_ = result && result->msg == CURLMSG_DONE && result->data.result == CURLE_OK ? End : Failed;
      } else if (buffer_.empty()) {
        if (curl_multi_poll(multi_, nullptr, 0, interrupted_ ? 25 : 250, nullptr) != CURLM_OK) return false;
      }
    }
    return !buffer_.empty() && state_ != Failed && !stopped();
  }
};
}  // namespace

bool served(const std::string& url) {
  const auto path = url.find('/', 8);
  return url.rfind("https://", 0) == 0 && url.find(".relay.invalid:") == 40 &&
         path != std::string::npos && url.compare(path, 7, "/media/") == 0;
}

void allowMedia(const std::string& id, std::shared_ptr<const Peer> pc, const std::string& token) {
  std::lock_guard lock(mutex);
  auto& previous = accessById[id];
  if (previous) {
    if (previous->token == token && previous->pc->pin == pc->pin &&
        previous->pc->authority == pc->authority) {
      previous->pc = std::move(pc);
      return;
    }
    previous->forgotten = true;
  }
  auto next = std::make_shared<Access>();
  next->pc = std::move(pc);
  next->token = token;
  previous = std::move(next);
}

void forgetMedia(const std::string& id) {
  std::lock_guard lock(mutex);
  if (const auto i = accessById.find(id); i != accessById.end()) {
    i->second->forgotten = true;
    accessById.erase(i);
  }
}

bool openMedia(const std::string& url, mpv_stream_cb_info& info, std::function<bool()> interrupted) {
  auto access = lookup(url);
  if (!access) return false;
  auto stream = std::make_unique<Stream>(url, std::move(access), std::move(interrupted));
  if (!stream->live()) {
    info.seek_fn = [](void* p, int64_t offset) { return static_cast<Stream*>(p)->seek(offset); };
    info.size_fn = [](void* p) { return static_cast<Stream*>(p)->size(); };
  }
  info.read_fn = [](void* p, char* out, uint64_t count) { return static_cast<Stream*>(p)->read(out, count); };
  info.cancel_fn = [](void* p) { static_cast<Stream*>(p)->cancel(); };
  info.close_fn = [](void* p) { delete static_cast<Stream*>(p); };
  info.cookie = stream.release();
  return true;
}

void addMedia(mpv_handle* mpv, StreamHealth* health) {
  mpv_stream_cb_add_ro(mpv, "relaymedia", health, [](void* data, char* uri, mpv_stream_cb_info* info) -> int {
    if (!openMedia("https" + std::string(uri + 10), *info)) return MPV_ERROR_LOADING_FAILED;
    static_cast<Stream*>(info->cookie)->health = static_cast<StreamHealth*>(data);
    return 0;
  });
}
}  // namespace relay
