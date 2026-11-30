#pragma once

#include "value_ranges.h"

#include <optional>

class VideoPlayer;
struct MenuCommand;
struct Settings;

// The sound: the volume and mute, which mpv applies, and the volume kept
// for all videos. Nothing else sets mpv's volume, so the one last set here
// is the volume, whatever mpv has reported yet. Main thread only.
class Sound {
 public:
  Sound(VideoPlayer& player, Settings& settings) : player(player), settings(settings) {}

  // At start: the volume kept.
  void start();
  // The volume as last set (mpv reports it a moment later).
  int volume() const { return volume_; }
  // Where Volume up (direction 1) or down (-1) takes it: by 5, within the
  // strip's slider; up never lowers one above that.
  int stepped(int direction) const { return stepped(direction, value_range::kVolume.most); }
  // SetVolume, StepVolume and ToggleMute; false for any other command.
  bool handle(const MenuCommand& c);
  // Each frame: the volume is kept a second after it changed, so at most
  // once a second while it keeps changing.
  void update(double now);
  // At the end: keeps what is still to be kept.
  void save();

 private:
  int stepped(int direction, int most) const;
  void set(int volume);

  VideoPlayer& player;
  Settings& settings;
  int volume_ = 100;
  std::optional<double> saveAt;
};
