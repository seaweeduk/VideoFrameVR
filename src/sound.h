// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "environment.h"
#include "xmath.h"

#include <optional>

class VideoPlayer;
struct MenuCommand;
struct MenuView;
struct Settings;
struct ScreenPlacement;
struct ShownPart;
struct RoomSeat;
struct AcousticSeat;
struct VideoSettings;

// The sound: the volume and mute, which mpv applies, up to the highest the
// user chose; and how much earlier it plays than the picture, for
// headphones that are late. Kept for all videos. Nothing else sets mpv's
// volume, so the one last set here is the volume, whatever mpv has reported
// yet. Main thread only.
class Sound {
 public:
  Sound(VideoPlayer& player, Settings& settings) : player(player), settings(settings) {}

  // At start: what is kept.
  void start();
  // The volume as last set (mpv reports it a moment later), and its highest.
  int volume() const { return volume_; }
  int most() const;
  // Milliseconds the sound plays earlier, as last set.
  int audioOffsetMs() const { return offsetMs_; }
  // Where Volume up (direction 1) or down (-1) takes it: by 5, up to most().
  int stepped(int direction) const;
  // Global output, speaker and mix controls.
  bool handle(const MenuCommand& c);
  // Each frame: the volume and the timing are kept a second after they
  // changed, so at most once a second while they keep changing.
  void update(double now);
  struct Listener {
    bool flatVideo, tracked;
    Vec3 head;
    Quat orientation;
    const ScreenPlacement& screen;
    const ShownPart& picture;
    Environment environment;
    const RoomSeat* seat;
    float floorY = -1.6f;
    bool roomVisible = true;
  };
  void listen(const Listener& listener, const VideoSettings& video);
  // At the end: keeps what is still to be kept.
  void save();
  void fill(MenuView& view) const;

 private:
  void set(int volume);

  VideoPlayer& player;
  Settings& settings;
  int volume_ = 100;
  int offsetMs_ = 0;
  int appliedMs_ = 0;
  int width_ = 100, effect_ = 50;
  int surroundDb_ = 0, lfeDb_ = 0;
  enum class Output { Ordinary, Spatial } output_ = Output::Ordinary;
  Environment environment_ = Environment::None;
  const RoomSeat* seat_ = nullptr;
  const AcousticSeat* acoustics_ = nullptr;
  std::optional<double> saveAt;
};
