// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "photo_preloader.h"

#include "color_profile.h"
#include "frame_scaler.h"
#include "media_decode.h"
#include "video_check.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>

namespace {

constexpr int kMaxSize = 16384;            // at most, else the shared image limit
constexpr size_t kUploadBytes = 8u << 20;  // per frame

// Decodes a photo at full size (at most maxSize) into RGBA, upright.
bool decodePhoto(const std::string& path, int maxSize, std::vector<uint32_t>& pixels, int& width,
                 int& height, VideoFormat& shownAs, Interrupt& interrupt) {
  if (Interrupt::check(&interrupt)) return false;
  MediaInput input(path, interrupt);
  AVFormatContext* format = input.format();
  if (!format) return false;
  AVCodecContext* codec = nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  bool ok = false;
  do {
    int stream = -1;
    codec = openVideoDecoder(format, stream, [](AVCodecContext* c) { c->thread_count = 0; });
    if (!codec || !decodeFirstFrame(format, codec, stream, packet, frame, 100, interrupt) ||
        !fillTransparent(codec, frame))
      break;

    const double scale =
        std::min({1.0, double(maxSize) / frame->width, double(maxSize) / frame->height});
    width = std::max(1, static_cast<int>(frame->width * scale));
    height = std::max(1, static_cast<int>(frame->height * scale));
    SwsContext* sws =
        frameScaler(nullptr, frame, frame->width, width, height, AV_PIX_FMT_RGBA, SWS_BICUBIC);
    if (!sws) break;
    const bool scaled = scaleInto(sws, frame, width, height, pixels);
    sws_freeContext(sws);
    if (!scaled) break;
    convertToSrgb(frame, AV_PIX_FMT_RGBA, pixels);
    // Camera orientation (EXIF), as FFmpeg reports it.
    rotatePixels(pixels, width, height, frameRotation(frame));
    shownAs = photoFormat(path, frame, width, height);
    ok = true;
  } while (false);
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&codec);
  return ok;
}

}  // namespace

struct PhotoPreloader::Worker {
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::string> wanted;
  std::optional<std::string> decoding;
  std::optional<Decoded> decoded;  // until the GL thread takes it
  // Those that couldn't be decoded or got no image, since the last show().
  std::vector<std::string> failed;
  std::atomic<bool> quit{false};
  bool stopped = false;

  bool hasFailed(const std::string& path) const {
    return std::find(failed.begin(), failed.end(), path) != failed.end();
  }
};

PhotoPreloader::~PhotoPreloader() {
  if (worker_.joinable()) {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->quit = true;
    state_->wake.notify_all();
    // A filesystem syscall may ignore FFmpeg's interrupt callback. The
    // worker owns only CPU data, so it can safely outlive the GL thread.
    const bool stopped = state_->wake.wait_for(lock, std::chrono::milliseconds(500),
                                              [this] { return state_->stopped; });
    lock.unlock();
    if (stopped) worker_.join();
    else worker_.detach();
  }
  for (Slot& s : slots_)
    if (s.image) interop_->retire(std::move(s.image));
}

void PhotoPreloader::start(GlInterop& interop) {
  interop_ = &interop;
  state_ = std::make_shared<Worker>();
  worker_ = std::thread(&PhotoPreloader::work, state_,
                        std::min(kMaxSize, static_cast<int>(interop.maxSize())));
}

void PhotoPreloader::show(const std::string& path) {
  current_ = path;
  next_.clear();
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->failed.clear();  // asked again: tried again
    want();
  }
  state_->wake.notify_one();
}

void PhotoPreloader::preload(const std::string& next) {
  next_ = next;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    want();
  }
  state_->wake.notify_one();
}

void PhotoPreloader::want() {
  Worker& w = *state_;
  w.wanted.clear();
  for (const std::string& path : {current_, next_}) {
    if (path.empty() || w.hasFailed(path)) continue;
    bool known = w.decoding == path || (w.decoded && w.decoded->path == path);
    known = known || slotWith(path);  // there, or on its way up
    if (!known) w.wanted.push_back(path);
  }
}

const PhotoPreloader::Slot* PhotoPreloader::slotWith(const std::string& path) const {
  for (const Slot& s : slots_)
    if (s.stage != Slot::Stage::Empty && s.path == path) return &s;
  return nullptr;
}

void PhotoPreloader::work(const std::shared_ptr<Worker>& worker, int maxSize) {
  Worker& w = *worker;
  while (true) {
    std::string path;
    {
      std::unique_lock<std::mutex> lock(w.mutex);
      w.wake.wait(lock, [&] { return w.quit || !w.wanted.empty(); });
      if (w.quit) break;
      path = w.wanted.front();
      w.wanted.pop_front();
      w.decoding = path;
    }
    Decoded slot;
    slot.path = path;
    Interrupt interrupt{std::chrono::seconds(10), w.quit};
    const bool ok = decodePhoto(path, maxSize, slot.pixels, slot.width, slot.height,
                                slot.format, interrupt);
    std::unique_lock<std::mutex> lock(w.mutex);
    if (w.quit) break;
    if (ok) {
      // One finished photo waits at a time, until the GL thread takes it.
      w.wake.wait(lock, [&] { return w.quit || !w.decoded; });
      if (w.quit) break;
      w.decoded = std::move(slot);
    } else {
      std::fprintf(stderr, "A photo can't be read or decoded\n");
      w.failed.push_back(path);
    }
    w.decoding.reset();
  }
  std::lock_guard<std::mutex> lock(w.mutex);
  w.stopped = true;
  w.wake.notify_all();
}

void PhotoPreloader::update() {
  std::optional<Decoded> taken;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    taken.swap(state_->decoded);
  }
  if (taken) state_->wake.notify_all();  // the worker may wait to hand over the next one
  if (current_.empty()) {
    for (Slot& s : slots_) {
      if (!s.image) continue;
      interop_->retire(std::move(s.image));
      s = {};
    }
    return;
  }
  if (taken) {
    Decoded& incoming = *taken;
    // Into a slot holding neither the current nor the next photo (else the
    // one not on screen).
    int index = shown_ == 0 ? 1 : 0;
    for (int i = 0; i < 2; ++i)
      if (slots_[i].path != current_ && slots_[i].path != next_) index = i;
    Slot& s = slots_[index];
    const int levels =
        1 + static_cast<int>(std::floor(std::log2(std::max(incoming.width, incoming.height))));
    std::unique_ptr<SharedImage> image =
        interop_->create(static_cast<uint32_t>(incoming.width),
                         static_cast<uint32_t>(incoming.height), static_cast<uint32_t>(levels),
                         "a photo");
    if (image) {
      // An upload not finished yet is abandoned with it.
      if (s.image) interop_->retire(std::move(s.image));
      static_cast<Decoded&>(s) = std::move(incoming);
      s.stage = Slot::Stage::Uploading;
      s.uploadedRows = 0;
      s.image = std::move(image);
      interop_->acquireForWrite(*s.image);
      interop_->keepInGl(*s.image, true);
    } else {
      // The slot keeps what it had.
      std::fprintf(stderr, "Photo (%dx%d) not shown: no image for it\n", incoming.width,
                   incoming.height);
      std::lock_guard<std::mutex> lock(state_->mutex);
      state_->failed.push_back(std::move(incoming.path));
    }
  }
  // A few megabytes per frame, so a 50 MP photo goes up over a few frames;
  // the photo on screen before the next one.
  const int first = slots_[1].path == current_ ? 1 : 0;
  for (int i : {first, 1 - first}) {
    Slot& s = slots_[i];
    if (s.stage != Slot::Stage::Uploading) continue;
    const int rows = std::max(1, static_cast<int>(kUploadBytes / (static_cast<size_t>(s.width) * 4)));
    const int count = std::min(rows, s.height - s.uploadedRows);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTextureSubImage2D(s.image->glTexture(), 0, 0, s.uploadedRows, s.width, count, GL_RGBA,
                        GL_UNSIGNED_BYTE,
                        s.pixels.data() + static_cast<size_t>(s.uploadedRows) * s.width);
    s.uploadedRows += count;
    if (s.uploadedRows >= s.height) {
      glGenerateTextureMipmap(s.image->glTexture());
      s.pixels.clear();
      s.pixels.shrink_to_fit();
      s.stage = Slot::Stage::Ready;
      interop_->keepInGl(*s.image, false);  // to Vulkan at the next publish
    }
    break;  // one slot per frame
  }
}

SharedImage* PhotoPreloader::image(const std::string& path, int& width, int& height,
                                   VideoFormat& format) {
  for (int i = 0; i < 2; ++i) {
    Slot& s = slots_[i];
    if (s.stage != Slot::Stage::Ready || s.path != path || s.image->inGl()) continue;
    shown_ = i;
    width = s.width;
    height = s.height;
    format = s.format;
    return s.image.get();
  }
  return nullptr;
}

PhotoPreloader::State PhotoPreloader::state() const {
  const Slot* s = slotWith(current_);
  if (s && s->stage == Slot::Stage::Ready && !s->image->inGl()) return State::Ready;
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->hasFailed(current_) ? State::Failed : State::Loading;
}
