// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "remote.h"

#include <mpv/stream_cb.h>

#include <memory>
#include <variant>

extern "C" {
#include <libavformat/avio.h>
}

struct AVFormatContext;

// Background input for FFmpeg from a remote file (remote.h), a server stream
// (stash_stream.h), or a disc image's main title (bluray.h: its first clip,
// local or remote). Keep it alive until after close_input().
class RemoteAvio {
 public:
  RemoteAvio();
  ~RemoteAvio();
  // Local paths (but disc images) need no custom IO and return true too.
  bool attach(AVFormatContext* format, const std::string& path, int requestBytes);
  void nextPreview() { requestsLeft_ = kRequests; }

 private:
  struct Http;
  static int read(void* opaque, uint8_t* out, int count);
  static int64_t seek(void* opaque, int64_t offset, int whence);
  int64_t size() const;
  // What it reads: a remote file, or a scene's or a disc's clip through its
  // callbacks; none for a local file.
  std::variant<std::monostate, std::unique_ptr<remote::File>, mpv_stream_cb_info, std::unique_ptr<Http>> source_;
  AVIOContext* io_ = nullptr;
  AVIOInterruptCB interrupt_{};
  int64_t position_ = 0;
  int requestBytes_ = 0;
  // Never scan through a poorly indexed file. One check, open or preview
  // point gets at most 384 KiB.
  static constexpr int kRequests = 12;
  int requestsLeft_ = kRequests;
};
