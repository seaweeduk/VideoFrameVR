// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gl_interop.h"
#include "video_format.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Shows photos: FFmpeg decodes them in a background thread, then they are
// uploaded into a mipmapped sRGB image shared with Vulkan a few megabytes
// per frame, so the headset's frames never stall (docs/vulkan-renderer.md,
// 3.5). GL uploads them, so automatic focus reads them as it reads video.
// The next photo is decoded ahead, so switching to it (by hand or in a
// slideshow) shows it at once. One that can't be read or decoded, or gets
// no image, is failed until it is shown again.
class PhotoPreloader {
 public:
  // The photo on screen's.
  enum class State : uint8_t {
    Loading,  // decoding or uploading
    Ready,    // all uploaded and handed to Vulkan: image() returns it
    Failed,   // couldn't be read or decoded, or no image could be made for it
  };

  PhotoPreloader() = default;
  PhotoPreloader(const PhotoPreloader&) = delete;
  PhotoPreloader& operator=(const PhotoPreloader&) = delete;
  // With the GL context current: what is left goes to `interop`'s retirement.
  ~PhotoPreloader();

  void start(GlInterop& interop);
  // The photo asked to open: on screen, decoded first, tried again if it
  // failed. Replaces earlier requests still waiting, the next one's too.
  void show(const std::string& path);
  // The photo to have ready next, after the one on screen. Neither is
  // decoded again if it failed.
  void preload(const std::string& next);
  // No photo is open: the next update() lets both go. One still being
  // decoded is dropped when it is done.
  void close() { show({}); }
  // GL thread, every frame inside GL's access window (gl_interop.h): uploads
  // a decoded photo a part at a time. A photo still uploading stays with GL.
  void update();
  // The photo `path` once it is all uploaded and handed to Vulkan, or
  // nullptr, with its size and the format it is taken for (photoFormat()).
  // It stays valid until the next update(). GL reads it after
  // GlInterop::acquireForGl().
  SharedImage* image(const std::string& path, int& width, int& height, VideoFormat& format);
  State state() const;

 private:
  struct Decoded {
    std::string path;
    int width = 0, height = 0;
    VideoFormat format;
    std::vector<uint32_t> pixels;  // RGBA, until uploaded
  };
  struct Slot : Decoded {
    enum class Stage : uint8_t {
      Empty,
      Uploading,  // pixels go up a part a frame; GL keeps the image
      Ready,      // all up, pixels freed
    };
    Stage stage = Stage::Empty;
    std::unique_ptr<SharedImage> image;  // full mip chain
    int uploadedRows = 0;
  };
  struct Worker;
  static void work(const std::shared_ptr<Worker>& worker, int maxSize);
  // With the worker's mutex held: what is still to decode, the photo on
  // screen first.
  void want();
  const Slot* slotWith(const std::string& path) const;

  GlInterop* interop_ = nullptr;
  Slot slots_[2];  // the current photo and the next one
  std::optional<int> shown_;  // the slot image() last returned
  std::string current_, next_;

  std::thread worker_;
  std::shared_ptr<Worker> state_;
};
