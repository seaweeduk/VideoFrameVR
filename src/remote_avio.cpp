#include "remote_avio.h"
#include "bluray.h"
#include "read_ahead.h"
#include "stash_stream.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

#include <cerrno>
#include <limits>

RemoteAvio::~RemoteAvio() {
  if (const auto* stream = std::get_if<mpv_stream_cb_info>(&source_)) stream->close_fn(stream->cookie);
  if (io_) av_freep(&io_->buffer);
  avio_context_free(&io_);
}

bool RemoteAvio::attach(AVFormatContext* format, const std::string& path) {
  mpv_stream_cb_info stream{};
  if (isStashScene(path)) {
    if (!openStashScene(path, stream)) return false;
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
  constexpr int kBufferSize = static_cast<int>(ReadAhead::kBlock);
  auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
  if (!buffer) return false;
  io_ = avio_alloc_context(buffer, kBufferSize, 0, this, read, nullptr, seek);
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
  if (offset < -base || offset > std::numeric_limits<int64_t>::max() - base)
    return AVERROR(EINVAL);
  self.position_ = base + offset;
  return self.position_;
}

int64_t RemoteAvio::size() const {
  if (const auto* file = std::get_if<std::unique_ptr<remote::File>>(&source_))
    return static_cast<int64_t>((*file)->size());
  const auto& stream = std::get<mpv_stream_cb_info>(source_);
  return stream.size_fn(stream.cookie);
}
