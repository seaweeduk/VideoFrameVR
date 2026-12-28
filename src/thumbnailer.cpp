// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "thumbnailer.h"

#include "color_profile.h"
#include "file_util.h"
#include "frame_scaler.h"
#include "media_decode.h"
#include "platform.h"
#include "thread_priority.h"
#include "app_dirs.h"
#include "remote.h"
#include "stash_images.h"  // encodeJpeg, decodeJpeg, trimImageFiles
#include "stash_stream.h"
#include "video_check.h"  // photoFormat
#include "video_format.h"

#include <cairo.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/log.h>
#include <libavutil/stereo3d.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sys/stat.h>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr size_t kMemoryBudget = 140 << 20;  // beyond that unwanted ones are dropped
constexpr uintmax_t kDiskBudget = uintmax_t{500} << 20;  // beyond that the least used go
// Goes up when thumbnails are made differently: those on disk are made anew
// as they are wanted, and the old ones go as the least used.
constexpr char kDiskVersion[] = " 2", kOldDiskVersion[] = "";  // 1.0.1 had none
using Clock = std::chrono::steady_clock;
using Size = Thumbnailer::Size;
// Lanczos, as Stash's covers are made.
constexpr int kSharp = SWS_LANCZOS | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;
constexpr auto kRetryInterval = std::chrono::seconds(60);
// Workers, each on its own file: from a network share each mostly waits on
// round trips. On the Frame they run on kFrameBackgroundCores.
constexpr int kWorkers = 3;

// Picks the GPU (CUDA) output format when the decoder offers it.
AVPixelFormat pickCuda(AVCodecContext*, const AVPixelFormat* formats) {
  for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f)
    if (*f == AV_PIX_FMT_CUDA) return *f;
  return formats[0];
}

// Crops a frame to one eye of a 3D video or photo (its format detected as the
// player does, but for a video's check of its eyes), of that to the middle filling 16:9.
bool cropToPicture(const std::string& path, AVFrame* frame) {
  // Upright, as the player shows it and takes its eyes from it.
  const FrameTurn turn = frameRotation(frame);
  int width = frame->width, height = frame->height;
  double pixel = pixelAspect(frame);
  if (turn.sideways()) {
    std::swap(width, height);
    pixel = 1 / pixel;
  }
  const int shownW = static_cast<int>(std::lround(width * std::max(pixel, 1.0)));
  const int shownH = static_cast<int>(std::lround(height / std::min(pixel, 1.0)));
  VideoFormat guessed = isPhotoFile(path) ? photoFormat(path, frame, width, height)
                                          : guessVideoFormat(path, shownW, shownH);
  // VR video is shown by angle and full 3D by its stored eyes, whatever
  // shape the file gives its pixels.
  if (guessed.projection != Projection::Flat) {
    guessed.stereo = guessVideoFormat(path, width, height).stereo;
    pixel = 1;
  } else if (guessed.stereo != StereoLayout::Mono && !turn.degrees) {
    StereoLayout tagged = StereoLayout::Mono;
    if (const AVFrameSideData* side = av_frame_get_side_data(frame, AV_FRAME_DATA_STEREO3D)) {
      const AVStereo3DType type = reinterpret_cast<const AVStereo3D*>(side->data)->type;
      if (type == AV_STEREO3D_SIDEBYSIDE) tagged = StereoLayout::SideBySide;
      if (type == AV_STEREO3D_TOPBOTTOM) tagged = StereoLayout::TopBottom;
    }
    if (fullStereoLayout(width, height, shownW, shownH, tagged) == guessed.stereo) pixel = 1;
  }
  const int eyeW = width / (guessed.stereo == StereoLayout::SideBySide ? 2 : 1);
  const int eyeH = height / (guessed.stereo == StereoLayout::TopBottom ? 2 : 1);
  int w = std::min(eyeW, static_cast<int>(eyeH * 16 / (9 * pixel)));
  int h = std::min(eyeH, static_cast<int>(eyeW * pixel * 9 / 16));
  if (w < 2 || h < 2) return false;
  int x = (eyeW - w) / 2, y = (eyeH - h) / 2;
  // The same part of the frame as it is stored: turned on to a full circle,
  // a quarter at a time, then flipped back.
  for (int degrees = turn.degrees; degrees % 360 != 0; degrees += 90) {
    x = std::exchange(y, x);
    x = height - x - h;
    std::swap(w, h);
    std::swap(width, height);
  }
  if (turn.flipped) y = height - y - h;
  frame->crop_left = x & ~1;
  frame->crop_top = y & ~1;
  frame->crop_right = width - frame->crop_left - w;
  frame->crop_bottom = height - frame->crop_top - h;
  return av_frame_apply_cropping(frame, AV_FRAME_CROP_UNALIGNED) >= 0;
}

// Decodes one frame (20% into a video, the picture of a photo) and makes the
// `size` picture of it. With `gpu` (a CUDA device), videos are decoded on
// the graphics card.
bool decodeFrame(const std::string& path, AVBufferRef* gpu, Size size,
                 std::vector<uint32_t>& pixels, Interrupt& interrupt) {
  if (Interrupt::check(&interrupt)) return false;
  MediaInput input(path, interrupt);
  AVFormatContext* format = input.format();
  if (!format) return false;
  AVCodecContext* codec = nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  AVFrame* downloaded = av_frame_alloc();
  const bool photo = isPhotoFile(path);
  bool ok = false;
  do {
    int stream = -1;
    codec = openVideoDecoder(format, stream, [gpu](AVCodecContext* c) {
      if (gpu) {
        c->hw_device_ctx = av_buffer_ref(gpu);
        c->get_format = pickCuda;
      } else {
        // On the CPU: one thread (bursts on all cores make the headset's
        // frames late). Not keyframes only (skip_frame): many files mark
        // pictures as keyframes the decoder doesn't take as such, and it
        // read on for tens of MB to the next one.
        c->thread_count = 1;
      }
    });
    if (!codec) break;
    // Timestamps count from the file's start time: hours in on a Blu-ray
    // disc's transport streams.
    const int64_t start = format->start_time != AV_NOPTS_VALUE ? format->start_time : 0;
    if (!photo && format->duration > 0)
      av_seek_frame(format, -1, start + format->duration / 5, AVSEEK_FLAG_BACKWARD);

    // On the CPU the keyframe alone: the frames after it cost as much again.
    if (!(gpu ? decodeFirstFrame(format, codec, stream, packet, frame, 3000, interrupt)
              : decodeKeyframe(format, codec, stream, packet, frame, 3000, interrupt)))
      break;
    if (frame->format == AV_PIX_FMT_CUDA) {  // copy the picture from the GPU
      if (av_hwframe_transfer_data(downloaded, frame, 0) < 0 ||
          av_frame_copy_props(downloaded, frame) < 0)
        break;
      std::swap(frame, downloaded);
    }

    if (photo) {  // shown as it is stored, but for its orientation
      if (!fillTransparent(codec, frame)) break;
      frame->sample_aspect_ratio = {1, 1};
      frame->color_trc = AVCOL_TRC_UNSPECIFIED;
    } else {
      labelAsPlayed(format, stream, frame);
    }
    if (!cropToPicture(path, frame)) break;
    SwsContext* sws = nullptr;
    ok = scaleAsPlayed(sws, frame, size.width, size.height, kSharp, pixels);
    sws_freeContext(sws);
    if (ok) convertToSrgb(frame, AV_PIX_FMT_BGRA, pixels);
  } while (false);
  av_frame_free(&frame);
  av_frame_free(&downloaded);
  av_packet_free(&packet);
  avcodec_free_context(&codec);
  return ok;
}

const cairo_user_data_key_t kPixelsKey{};

void freePixels(void* pixels) { delete static_cast<std::vector<uint32_t>*>(pixels); }

// The picture as an opaque surface that owns its pixels, made at `to` from
// the gallery's (`from`) on the worker, so the GL thread pastes it as it is.
cairo_surface_t* makeSurface(std::vector<uint32_t> pixels, Size from, Size to) {
  if (to.width != from.width || to.height != from.height) {
    pixels.resize(pixels.size() + 64);  // swscale may read past the last row
    AVFrame* frame = av_frame_alloc();
    if (!frame) return nullptr;
    frame->data[0] = reinterpret_cast<uint8_t*>(pixels.data());
    frame->linesize[0] = from.width * 4;
    frame->width = from.width;
    frame->height = from.height;
    frame->format = AV_PIX_FMT_BGRA;
    std::vector<uint32_t> shrunk;
    SwsContext* sws = frameScaler(nullptr, frame, from.width, to.width, to.height,
                                  AV_PIX_FMT_BGRA, kSharp);
    const bool ok = sws && scaleInto(sws, frame, to.width, to.height, shrunk);
    sws_freeContext(sws);
    av_frame_free(&frame);
    if (!ok) return nullptr;
    pixels = std::move(shrunk);
  }
  auto* owned = new std::vector<uint32_t>(std::move(pixels));
  cairo_surface_t* surface = cairo_image_surface_create_for_data(
      reinterpret_cast<unsigned char*>(owned->data()), CAIRO_FORMAT_RGB24, to.width, to.height,
      to.width * 4);
  cairo_surface_set_user_data(surface, &kPixelsKey, owned, freePixels);
  return surface;
}

size_t bytesOf(cairo_surface_t* surface) {
  return surface ? static_cast<size_t>(cairo_image_surface_get_stride(surface)) *
                       cairo_image_surface_get_height(surface)
                 : 0;
}

// A file's thumbnail in the disk cache, named by a hash (FNV-1a, 64 bit) of
// its path (a Stash scene's: its file's oshash), size and modification time:
// no names show, and a changed file gets a new one.
std::string diskName(const std::string& path, const struct stat& file,
                     const char* version = kDiskVersion) {
  const std::string key = path + '\n' + std::to_string(file.st_size) + ' ' +
                          std::to_string(file.st_mtim.tv_sec) + '.' +
                          std::to_string(file.st_mtim.tv_nsec) + version;
  uint64_t h = 14695981039346656037ull;
  for (const unsigned char c : key) h = (h ^ c) * 1099511628211ull;
  char name[24];
  std::snprintf(name, sizeof(name), "%016llx.jpg", static_cast<unsigned long long>(h));
  return name;
}

// The gallery's picture from the disk cache, if it is there at that size.
bool readDisk(const fs::path& file, Size size, std::vector<uint32_t>& pixels) {
  std::ifstream in(file, std::ios::binary);
  const std::string data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  int width = 0, height = 0;
  return !data.empty() && decodeJpeg(data, pixels, width, height) && width == size.width &&
         height == size.height;
}

// Through a temporary file renamed over the target, so a crash never leaves
// half a file under the real name. The bytes written, 0 on failure.
uintmax_t writeDisk(const fs::path& file, const std::vector<uint32_t>& pixels, Size size) {
  std::string data;
  if (!encodeJpeg(pixels, size.width, size.height, data)) return 0;
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::path temp = file;
  temp += ".tmp";
  std::ofstream out(temp, std::ios::binary | std::ios::trunc);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  if (out) fs::rename(temp, file, ec);
  if (!out || ec) {
    fs::remove(temp, ec);
    return 0;
  }
  return data.size();
}

// The CUDA device all workers decode with, made with the first video. It
// holds about 260 MB of video memory, so it is let go once no video has been
// decoded for kRetryInterval, and made again when needed. One that couldn't
// be made is tried again after as long.
class CudaDevice {
 public:
  CudaDevice() = default;
  CudaDevice(const CudaDevice&) = delete;
  CudaDevice& operator=(const CudaDevice&) = delete;
  ~CudaDevice() { av_buffer_unref(&device_); }

  // A reference to it for one decode, made first if it wasn't tried since
  // it was let go; null if it can't be. Given back with giveBack().
  AVBufferRef* take() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == State::NotTried) {
      used_ = Clock::now();
      if (av_hwdevice_ctx_create(&device_, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0) < 0) {
        device_ = nullptr;
        state_ = State::Failed;
      } else {
        state_ = State::Open;
      }
    }
    if (state_ != State::Open) return nullptr;
    used_ = Clock::now();
    return av_buffer_ref(device_);
  }
  void giveBack(AVBufferRef*& reference) {
    av_buffer_unref(&reference);
    std::lock_guard<std::mutex> lock(mutex_);
    used_ = Clock::now();
  }
  // Between files: let go unused for kRetryInterval, or tried again that
  // long after it failed.
  void rest() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != State::NotTried && Clock::now() - used_ > kRetryInterval) {
      av_buffer_unref(&device_);
      state_ = State::NotTried;
    }
  }

 private:
  enum class State { NotTried, Failed, Open };
  std::mutex mutex_;
  State state_ = State::NotTried;
  AVBufferRef* device_ = nullptr;  // while Open
  Clock::time_point used_;         // Failed: when it was tried; Open: last used
};

}  // namespace

struct Thumbnailer::Worker {
  struct Cached {
    struct stat file{};
    Clock::time_point checked;
    bool ok = false;
    int width = 0;  // of the surface made
  };
  Size gallery, list;
  fs::path dir;  // the disk cache
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<std::string> queue;
  std::set<std::string> busy;  // files a worker is on
  std::vector<std::string> wanted;
  int width = 0;  // how wide the wanted ones are drawn
  std::map<std::string, Cached> cache;
  std::map<std::string, std::pair<uint64_t, int64_t>> listed;  // listed(): size and date
  Clock::time_point listedAt;
  std::vector<Frame> finished;
  std::atomic<bool> quit{false};
  std::atomic<bool> playing{false};
  int stopped = 0;  // workers
  // Writing to the disk cache and trimming it, one worker at a time.
  std::mutex diskMutex;
  bool trimmed = false;  // once at start
  uintmax_t diskBytes = 0;
  CudaDevice gpu;
  ~Worker() {
    for (const Frame& frame : finished)
      if (frame.surface) cairo_surface_destroy(frame.surface);
  }
};

Thumbnailer::~Thumbnailer() {
  if (!workers_.empty()) {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->quit = true;
    state_->wake.notify_all();
    // Filesystem syscalls need not honor FFmpeg's interrupt callback. The
    // workers own their state, so even a stuck mount cannot hold up shutdown.
    const bool stopped = state_->wake.wait_for(lock, std::chrono::milliseconds(500), [this] {
      return state_->stopped == static_cast<int>(workers_.size());
    });
    lock.unlock();
    for (std::thread& worker : workers_) stopped ? worker.join() : worker.detach();
  }
  for (auto& [path, surface] : done_)
    if (surface) cairo_surface_destroy(surface);
}

// 16:9, rounded up: the picture covers a box that size (drawThumbnail()).
void Thumbnailer::setSizes(int galleryWidth, int listWidth) {
  gallery_ = {galleryWidth, (galleryWidth * 9 + 15) / 16};
  list_ = {listWidth, (listWidth * 9 + 15) / 16};
}

void Thumbnailer::start() {
  av_log_set_level(AV_LOG_QUIET);  // FFmpeg messages could name files
  state_ = std::make_shared<Worker>();
  state_->gallery = gallery_;
  state_->list = list_;
  state_->dir = cacheDir() / "thumbnails";
  for (int i = 0; i < kWorkers; ++i) workers_.emplace_back(&Thumbnailer::work, state_);
}

cairo_surface_t* Thumbnailer::find(const std::string& path) const {
  const auto it = done_.find(path);
  return it != done_.end() ? it->second : nullptr;
}

bool Thumbnailer::tried(const std::string& path) const {
  return done_.count(path) > 0 || isPartialDownload(path);
}

void dropThumbnail(const std::string& path, uint64_t size, int64_t seconds, long nanos) {
  struct stat file {};
  file.st_size = static_cast<off_t>(size);
  file.st_mtim.tv_sec = seconds;
  file.st_mtim.tv_nsec = nanos;
  std::error_code ec;
  for (const char* version : {kDiskVersion, kOldDiskVersion})
    fs::remove(cacheDir() / "thumbnails" / diskName(path, file, version), ec);
}

void Thumbnailer::want(const std::vector<std::string>& listed, int width) {
  // Never a partial download: its frames would be of a file still growing,
  // and its reading another handle on a file its browser must rename. It
  // keeps the placeholder of a video without one.
  std::vector<std::string> paths;
  paths.reserve(listed.size());
  for (const std::string& path : listed)
    if (!isPartialDownload(path)) paths.push_back(path);
  wanted_ = std::set<std::string>(paths.begin(), paths.end());
  if (!state_) return;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->wanted = paths;
    state_->width = width;
    state_->queue.assign(paths.begin(), paths.end());
  }
  state_->wake.notify_all();
}

void Thumbnailer::listed(const std::vector<FolderListing::Entry>& entries) {
  if (!state_) return;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->listed.clear();
  state_->listedAt = Clock::now();
  for (const auto& e : entries)
    if (e.size && e.modified) state_->listed[e.path] = {e.size, e.modified};
}

void Thumbnailer::setPlaying(bool playing) {
  if (!state_ || playing == playing_) return;
  playing_ = playing;
  state_->playing = playing;
  if (playing) return;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);  // those left out meanwhile
    state_->queue.assign(state_->wanted.begin(), state_->wanted.end());
  }
  state_->wake.notify_all();
}

void Thumbnailer::work(const std::shared_ptr<Worker>& worker) {
  // Behind playback and the menu; on the Frame on kFrameBackgroundCores.
  runInBackground(Background::Decoding);
  const Size gallery = worker->gallery;
  // Thumbnails made before are read back from disk, much quicker than made.
  const fs::path& dir = worker->dir;
  {
    std::lock_guard<std::mutex> lock(worker->diskMutex);
    if (!std::exchange(worker->trimmed, true)) worker->diskBytes = trimImageFiles(dir, kDiskBudget);
  }
  while (true) {
    worker->gpu.rest();
    std::string path;
    Size size;
    std::optional<Worker::Cached> cached;  // none: not tried before
    struct stat file{};
    {
      std::unique_lock<std::mutex> lock(worker->mutex);
      if (!worker->wake.wait_for(lock, kRetryInterval,
                                [&] { return worker->quit || !worker->queue.empty(); })) {
        worker->queue.assign(worker->wanted.begin(), worker->wanted.end());
      }
      if (worker->quit) break;
      if (worker->queue.empty()) continue;
      path = worker->queue.front();
      worker->queue.pop_front();
      if (!worker->busy.insert(path).second) continue;  // another worker has it
      size = worker->width <= worker->list.width ? worker->list : gallery;
      const auto it = worker->cache.find(path);
      if (it != worker->cache.end()) {
        cached = it->second;
        // Redraws request the same files repeatedly. Revisit checks are cheap
        // on the worker; failures get at most one attempt per minute.
        const auto interval = cached->ok ? std::chrono::seconds(1) : kRetryInterval;
        if ((!cached->ok || cached->width == size.width) && Clock::now() - cached->checked < interval) {
          worker->busy.erase(path);
          continue;
        }
      } else if (const auto l = worker->listed.find(path);
                 l != worker->listed.end() && Clock::now() - worker->listedAt < std::chrono::seconds(1)) {
        file.st_size = l->second.first;
        file.st_mtim.tv_sec = l->second.second;
      }
    }
    // Leaves the file to the others again however this pass ends.
    struct Done {
      Worker& worker;
      const std::string& path;
      ~Done() {
        std::lock_guard<std::mutex> lock(worker.mutex);
        worker.busy.erase(path);
      }
    } done{*worker, path};
    // A video started (playing): the decode stops.
    Interrupt interrupt{std::chrono::seconds(10), worker->quit, &worker->playing};
    bool exists;
    std::string key = path;  // of its disk cache's name
    std::vector<uint32_t> pixels;  // at the gallery's size
    bool ok = file.st_mtim.tv_sec && readDisk(dir / diskName(key, file), gallery, pixels);
    if (ok) {
      exists = true;
    } else if (remote::isRemote(path)) {
      remote::Entry entry;
      exists = remote::stat(path, entry) == remote::Status::Ok;
      file.st_size = entry.size;
      file.st_mtim.tv_sec = entry.modified;
    } else if (isStashScene(path)) {
      // A scene read from Stash's stream, as the catalog knows its file: one
      // made before asks Stash nothing.
      const FileFingerprint known = stashSceneFile(path);
      exists = !known.oshash.empty();
      file.st_size = static_cast<off_t>(known.size);
      file.st_mtim.tv_sec = known.mtime;
      key = "stash:" + known.oshash;
    } else {
      exists = stat(path.c_str(), &file) == 0;
    }
    if (worker->quit) break;
    if (exists && cached && cached->ok && cached->width == size.width &&
        file.st_size == cached->file.st_size && file.st_mtim.tv_sec == cached->file.st_mtim.tv_sec &&
        file.st_mtim.tv_nsec == cached->file.st_mtim.tv_nsec) {
      std::lock_guard<std::mutex> lock(worker->mutex);
      worker->cache[path].checked = Clock::now();
      continue;
    }
    Frame frame;
    frame.path = path;
    const fs::path stored = dir / diskName(key, file);
    ok = ok || (exists && readDisk(stored, gallery, pixels));
    std::error_code ec;
    if (ok) fs::last_write_time(stored, fs::file_time_type::clock::now(), ec);  // used: kept longer
    if (exists && !ok && worker->playing) continue;  // made once it stops (setPlaying())
    if (exists && !ok) {
      // Photos on the CPU; videos on the GPU, else (e.g. H.264 wider than
      // NVDEC handles) on the CPU. A video that failed both is retried on the
      // CPU only, so its retries don't keep the CUDA context. The Frame has
      // no CUDA.
      const bool photo = isPhotoFile(path);
      const bool retry = cached && !cached->ok;
      AVBufferRef* gpu = nullptr;  // this decode's reference to the shared device
      if (!kStandaloneHeadset && !photo && !retry && !Interrupt::check(&interrupt))
        gpu = worker->gpu.take();
      ok = gpu && decodeFrame(path, gpu, gallery, pixels, interrupt);
      if (gpu) worker->gpu.giveBack(gpu);
      if (!ok) ok = decodeFrame(path, nullptr, gallery, pixels, interrupt);
      if (!ok && worker->playing) continue;  // stopped, not failed
      if (ok) {
        std::lock_guard<std::mutex> lock(worker->diskMutex);
        worker->diskBytes += writeDisk(stored, pixels, gallery);
        if (worker->diskBytes > kDiskBudget) worker->diskBytes = trimImageFiles(dir, kDiskBudget);
      }
    }
    if (ok) frame.surface = makeSurface(std::move(pixels), gallery, size);
    std::lock_guard<std::mutex> lock(worker->mutex);
    worker->cache[path] = {file, Clock::now(), frame.surface != nullptr, size.width};
    if (!worker->quit) worker->finished.push_back(std::move(frame));
  }
  std::lock_guard<std::mutex> lock(worker->mutex);
  ++worker->stopped;
  worker->wake.notify_all();
}

bool Thumbnailer::update() {
  if (!state_) return false;
  std::vector<Frame> frames;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    frames.swap(state_->finished);
  }
  if (frames.empty()) return false;
  for (const Frame& frame : frames) {
    auto& surface = done_[frame.path];
    doneBytes_ -= bytesOf(surface);
    if (surface) cairo_surface_destroy(surface);
    surface = frame.surface;
    doneBytes_ += bytesOf(surface);
  }
  if (doneBytes_ > kMemoryBudget) {
    // Make room: drop the thumbnails that are not wanted at the moment.
    for (auto it = done_.begin(); it != done_.end();) {
      if (wanted_.count(it->first)) {
        ++it;
        continue;
      }
      doneBytes_ -= bytesOf(it->second);
      if (it->second) cairo_surface_destroy(it->second);
      {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->cache.erase(it->first);
      }
      it = done_.erase(it);
    }
  }
  return true;
}
