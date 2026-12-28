// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"
#include "texture.h"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <deque>
#include <vector>

class Uploader;
typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;

// A cairo drawing surface with a matching Vulkan image (B8G8R8A8_SRGB:
// cairo's byte order, premultiplied alpha, a few mip levels) that it is
// uploaded to. Uploads copy their pixels at once and wait, in order with
// the shifts, for the next drawn frame to record them before its eye passes; the
// mip levels are then rebuilt once (docs/vulkan-renderer.md, 3.6).
class CairoCanvas {
 public:
  CairoCanvas() = default;
  CairoCanvas(const CairoCanvas&) = delete;
  CairoCanvas& operator=(const CairoCanvas&) = delete;
  // Retires the images through GpuContext.
  ~CairoCanvas();

  // Drawn in width × height units; the surface and the image have `scale`
  // pixels per unit (sharper text for the same drawing). scrolls: shiftUp()
  // is used, which needs a spare image of the same size.
  bool init(Uploader& uploader, int width, int height, float scale = 1.0f, bool scrolls = false);
  // The surface alone, without an image: uploads and shifts are dropped and
  // texture() has nothing (drawing and measuring without a GPU).
  bool init(int width, int height, float scale = 1.0f);

  cairo_t* cr() const { return cr_; }
  cairo_surface_t* surface() const { return surface_; }
  int width() const { return width_; }    // in units
  int height() const { return height_; }

  // Makes the surface transparent (only rows [firstRow, endRow) if given).
  void clear(int firstRow = 0, int endRow = -1);
  // When an upload to the image shown must be seen: in the next refresh
  // (a frame is drawn for it), or with the next frame drawn anyway (the
  // clock's minute or the playing position's second). Kept: with that one too,
  // and copied only then, so the surface isn't drawn on while uploading().
  enum class Show { Now, WithNextFrame, Kept };
  // Copies the surface (or its rows [firstRow, endRow) and columns
  // [firstColumn, endColumn), in units) to the image, as of now: later
  // drawing does not change what this upload shows.
  void upload(int firstRow = 0, int endRow = -1, int firstColumn = 0, int endColumn = -1,
              Show show = Show::Now);
  bool uploading() const { return !ops_.empty(); }
  // A complete replacement, uploaded in pieces to the scrolling spare. The
  // previous texture stays visible until finishUpdate(), before frame recording;
  // the next frame makes the replacement's mip levels, with or without uploads.
  // False while uploads to the visible image still await frame recording.
  bool beginUpdate();
  void finishUpdate();
  // Moves the image's pixels within x0..x1, y0..y1 (units) up by dy units
  // (down if negative), on the GPU, after the uploads before it: what leaves
  // the rectangle is dropped, what it uncovers keeps its old pixels until
  // drawn and uploaded. The surface is not changed. dy should be whole
  // pixels. Not during a replacement, whose spare is the image shown.
  void shiftUp(int x0, int y0, int x1, int y1, double dy);
  // What the scene samples; nullptr until something has been uploaded.
  const Texture* texture() const {
    return step_ == Step::Shown || step_ == Step::Replacing ? &texture_ : nullptr;
  }
  // True once if the waiting operations grew too big (no frames were drawn
  // for long) and were dropped: the owner draws and uploads all of it again.
  bool takeLost();

  // For Uploader: the staging bytes the waiting operations need, and
  // recording them.
  VkDeviceSize pendingBytes(VkDeviceSize alignment) const;
  void record(VkCommandBuffer cmd, Uploader& uploader);
  // The waiting operations change what texture() shows: the next refresh
  // must be a drawn frame. Uploads to a replacement still hidden, and those
  // shown WithNextFrame or Kept, wait for one drawn anyway.
  bool needsFrame() const;

 private:
  // An upload (its pixels, rows of x1 - x0, unless Kept) or a shift by dy, in pixels.
  struct Op {
    bool shift = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, dy = 0;
    Show show = Show::Now;
    std::vector<uint8_t> pixels;
    size_t bytes() const { return shift ? 0 : static_cast<size_t>(x1 - x0) * (y1 - y0) * 4; }
  };
  void push(Op op);
  // Shown, but its last frame left it without mip levels, or never drew it.
  bool unfinished() const { return step_ == Step::Shown && (!cleared_ || transfer_); }

  // What texture() is. Uploads go to image_ all along.
  enum class Step {
    Empty,      // nothing yet
    Filling,    // nothing until finishUpdate(): the first image, uploaded in pieces
    Shown,      // image_
    Replacing,  // the image before (spare_) until finishUpdate()
  };

  Uploader* uploader_ = nullptr;
  GpuImage image_, spare_;
  Texture texture_;
  Step step_ = Step::Empty;
  // What the frames recorded so far left image_ as: cleared by the first of
  // them (since a replacement began), and in TRANSFER_DST without mip levels.
  bool cleared_ = false;
  bool transfer_ = false;
  bool lost_ = false;
  std::deque<Op> ops_;
  VkDeviceSize pendingPixelBytes_ = 0;
  cairo_surface_t* surface_ = nullptr;
  cairo_t* cr_ = nullptr;
  int width_ = 0, height_ = 0;
  float scale_ = 1.0f;
  int pixelWidth_ = 0, pixelHeight_ = 0;
};
