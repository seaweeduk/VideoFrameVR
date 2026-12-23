// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "accent.h"
#include "cairo_canvas.h"
#include "frame_scene.h"
#include "title_timeline.h"

#include <optional>

struct MenuCommand;
struct Strings;

// The prompt shares the playback strip's label. Only the strip takes a press.
const char* skipLabel(SkipOffer offer, const Strings& text);
MenuCommand skipCommand(SkipOffer offer);

class SkipPrompt {
 public:
  struct Frame {
    std::optional<SkipOffer> offer;
    const VideoDraw* video = nullptr;
    Vec3 head;
    Mat4 view;
    Accent accent;
  };

  bool init(Uploader& uploader);
  void addTo(std::vector<OverlayDraw>& overlays, const Frame& frame, double now, bool menuOpen);

 private:
  struct Placement {
    Vec3 head;
    Mat4 view;
    int width;
  };
  struct Window {
    uint64_t generation;
    double until;
    std::optional<Placement> placement;
  };
  std::optional<Window> window_;
  CairoCanvas canvas_;
};
