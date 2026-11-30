#pragma once

#include <optional>

class VideoPlayer;
struct MenuCommand;
struct MenuView;
struct Settings;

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
  // SetVolume, StepVolume, ToggleMute, SetMaxVolume and SetAudioOffset;
  // false for any other command.
  bool handle(const MenuCommand& c);
  // Each frame: the volume and the timing are kept a second after they
  // changed, so at most once a second while they keep changing.
  void update(double now);
  // At the end: keeps what is still to be kept.
  void save();
  void fill(MenuView& view) const;

 private:
  void set(int volume);

  VideoPlayer& player;
  Settings& settings;
  int volume_ = 100;
  int offsetMs_ = 0;
  std::optional<double> saveAt;
};
