// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "remote_avio.h"
#include "bluray.h"
#include "location.h"
#include "range_fingerprint.h"
#include "read_ahead.h"
#include "relay_media.h"
#include "stash_stream.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <mutex>

// FFmpeg shares a log callback with playback. Keep background HTTP failures
// local to this reader. Only direct files use it.
struct RemoteAvio::Http {
  CURL* curl = curl_easy_init();
  int64_t length = -1;
  uint8_t* next = nullptr;
  size_t left = 0;
  HttpRange range;

  ~Http() { curl_easy_cleanup(curl); }
  static size_t write(char* data, size_t size, size_t count, void* opaque) {
    auto& file = *static_cast<Http*>(opaque);
    const size_t n = size * count;
    if (n > file.left) return 0;
    std::memcpy(file.next, data, n);
    file.next += n;
    file.left -= n;
    return n;
  }
  static int cancel(void* opaque, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto& cb = *static_cast<AVIOInterruptCB*>(opaque);
    return cb.callback && cb.callback(cb.opaque);
  }
  void setup(const char* url, AVIOInterruptCB& interrupt) {
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HttpRange::header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &range);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancel);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &interrupt);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  }
  int read(int64_t at, uint8_t* out, int count) {
    if (length >= 0 && at >= length) return 0;
    // One background request at a time across checks and scrubbing.
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    const uint64_t end = static_cast<uint64_t>(at) + count - 1;
    const auto bytes = std::to_string(at) + "-" + std::to_string(end);
    curl_easy_setopt(curl, CURLOPT_RANGE, bytes.c_str());
    next = out;
    left = count;
    range = {};
    if (curl_easy_perform(curl) != CURLE_OK) return -1;
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    const int got = count - static_cast<int>(left);
    if (status != 206 || !range.total || range.total > INT64_MAX ||
        range.from != static_cast<uint64_t>(at) || range.to != std::min(end, range.total - 1) ||
        range.to - range.from + 1 != static_cast<uint64_t>(got) ||
        (length >= 0 && range.total != static_cast<uint64_t>(length))) return -1;
    length = static_cast<int64_t>(range.total);
    return got;
  }
};

RemoteAvio::RemoteAvio() = default;

RemoteAvio::~RemoteAvio() {
  if (const auto* stream = std::get_if<mpv_stream_cb_info>(&source_)) stream->close_fn(stream->cookie);
  if (io_) av_freep(&io_->buffer);
  avio_context_free(&io_);
}

bool RemoteAvio::attach(AVFormatContext* format, const std::string& path, int requestBytes) {
  mpv_stream_cb_info stream{};
  auto interrupted = [cb = format->interrupt_callback] {
    return cb.callback && cb.callback(cb.opaque);
  };
  if (relay::served(path)) {
    if (!relay::openMedia(path, stream, interrupted)) return false;
    source_ = stream;
    if (!stream.seek_fn || !stream.size_fn) return false;
  } else if (requestBytes > 0) {
    if (!isHttpLink(path)) return false;
    auto http = std::make_unique<Http>();
    if (!http->curl) return false;
    http->setup(path.c_str(), interrupt_);
    source_ = std::move(http);
    requestBytes_ = requestBytes;
  } else if (isStashScene(path) || isMovieTvItem(path)) {
    if (!openServerStream(path, stream, interrupted)) return false;
    source_ = stream;
  } else if (bdmv::isDiscImage(path)) {
    if (!bdmv::openFirstClip(path, stream)) return false;
    source_ = stream;
  } else {
    if (!remote::isRemote(path)) return true;
    remote::Status status;
    auto file = remote::File::open(path, status);
    if (!file) return false;
    source_ = std::move(file);
  }
  // A remote read's most (File::read): each waits its turn behind playback.
  const int bytes = requestBytes_ ? requestBytes_ : static_cast<int>(ReadAhead::kBlock);
  auto* buffer = static_cast<uint8_t*>(av_malloc(bytes));
  if (!buffer) return false;
  io_ = avio_alloc_context(buffer, bytes, 0, this, read, nullptr, seek);
  if (!io_) {
    av_free(buffer);
    return false;
  }
  interrupt_ = format->interrupt_callback;
  format->pb = io_;
  format->flags |= AVFMT_FLAG_CUSTOM_IO;
  return true;
}

int RemoteAvio::read(void* opaque, uint8_t* out, int count) {
  auto& self = *static_cast<RemoteAvio*>(opaque);
  if (self.interrupt_.callback && self.interrupt_.callback(self.interrupt_.opaque))
    return AVERROR_EXIT;
  int64_t n;
  if (const auto* file = std::get_if<std::unique_ptr<remote::File>>(&self.source_)) {
    n = (*file)->read(self.position_, out, count);
  } else if (auto* http = std::get_if<std::unique_ptr<Http>>(&self.source_)) {
    if (!*http || self.requestsLeft_ <= 0) return AVERROR(EIO);
    --self.requestsLeft_;
    n = (*http)->read(self.position_, out, std::min(count, self.requestBytes_));
    if (n < 0) http->reset();  // don't retry a refused address at the next keyframe
  } else {
    const auto& stream = std::get<mpv_stream_cb_info>(self.source_);
    n = stream.seek_fn(stream.cookie, self.position_) < 0
            ? -1
            : stream.read_fn(stream.cookie, reinterpret_cast<char*>(out), count);
  }
  if (n < 0) return AVERROR(EIO);
  if (!n) return AVERROR_EOF;
  self.position_ += n;
  return static_cast<int>(n);
}

int64_t RemoteAvio::seek(void* opaque, int64_t offset, int whence) {
  auto& self = *static_cast<RemoteAvio*>(opaque);
  whence &= ~AVSEEK_FORCE;
  if (whence == AVSEEK_SIZE) return self.size();
  int64_t base = 0;
  if (whence == SEEK_CUR) base = self.position_;
  else if (whence == SEEK_END) base = self.size();
  else if (whence != SEEK_SET) return AVERROR(EINVAL);
  if (base < 0 || offset < -base || offset > std::numeric_limits<int64_t>::max() - base)
    return AVERROR(EINVAL);
  self.position_ = base + offset;
  return self.position_;
}

int64_t RemoteAvio::size() const {
  if (const auto* http = std::get_if<std::unique_ptr<Http>>(&source_)) return *http ? (*http)->length : -1;
  if (const auto* file = std::get_if<std::unique_ptr<remote::File>>(&source_))
    return static_cast<int64_t>((*file)->size());
  const auto& stream = std::get<mpv_stream_cb_info>(source_);
  return stream.size_fn(stream.cookie);
}
