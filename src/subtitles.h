// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "flat_screen.h"
#include "picture_subtitles.h"
#include "subtitle_overlay.h"
#include "xmath.h"

#include <cstdint>

class Uploader;
class VideoPlayer;
struct FrameScene;
struct MenuCommand;
struct PanelItem;
struct Settings;
struct VideoDraw;
struct VideoFormat;

// The subtitles: mpv's in the frame, or floating ones (text drawn here, in
// front of the flat screen or below the line of sight in surround video),
// and picture subtitles where the disc puts them; with the user's size,
// raise and distance. Main thread only.
class Subtitles {
 public:
  Subtitles(VideoPlayer& player, Settings& settings, Uploader& uploader)
      : player_(player), settings_(settings), pictures_(uploader) {}

  // At startup: the canvas for floating text; false if it could not be made.
  bool init(Uploader& uploader) { return text_.init(uploader); }
  // At start: the size and raise kept.
  void start();
  // SetSubtitleSize, SetSubtitleRaise and SetSubtitleDistance; false for
  // any other command.
  bool handle(const MenuCommand& c);
  // Each frame: floating or in the frame, for the running video's format,
  // and in the frame above the part of it hidden below the shown part.
  void update(const VideoFormat& format, const ShownPart& shown);

  // What drawing them needs this frame (buildScene).
  struct Frame {
    bool open = false;
    bool headValid = false;
    Vec3 headPos;
    Quat headRot;
    bool loading = false;
    bool picture = false;  // a video's picture is drawn (scene.video), not a photo's
  };
  // Floating text into the scene's overlays; picture subtitles into its
  // onPicture on a flat screen, else into its overlays.
  void addTo(FrameScene& scene, const Frame& frame);
  // PictureSubtitles::version(), for FrameReuse.
  uint64_t pictureVersion() const { return pictures_.version(); }

 private:
  void placeText(PanelItem& item, const VideoDraw& video, Vec3 headPos, float headYaw) const;
  Mat4 canvasAhead(Vec3 headPos, float headYaw, float eyeAspect) const;

  VideoPlayer& player_;
  Settings& settings_;
  SubtitleOverlay text_;
  PictureSubtitles pictures_;
};
