// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "cairo_canvas.h"

#include <string>

// Renders the current subtitle line as outlined text into a texture, so it
// can float in front of the viewer for 3D and surround video.
class SubtitleOverlay {
 public:
  static constexpr int kWidth = 2000;
  static constexpr int kHeight = 400;
  static constexpr float kAspect = static_cast<float>(kWidth) / kHeight;
  static constexpr int kFontSize = 72;

  bool init(Uploader& uploader) { return canvas_.init(uploader, kWidth, kHeight); }

  void setText(const std::string& text);
  bool empty() const { return text_.empty(); }
  // Texture (sRGB, premultiplied alpha) with the text at the bottom edge.
  const Texture* texture();
  // The share of the texture's height that is empty above the text; after texture().
  float emptyAbove() const { return emptyAbove_; }

 private:
  CairoCanvas canvas_;
  std::string text_;
  bool dirty_ = true;
  float emptyAbove_ = 0;
};
