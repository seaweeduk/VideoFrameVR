#include "sound.h"

#include "menu_command.h"
#include "playback_state.h"
#include "settings.h"
#include "video_player.h"

#include <algorithm>

void Sound::start() { set(settings.volume); }

int Sound::stepped(int direction, int most) const {
  using value_range::kVolumeStep;
  return direction > 0 ? std::max(volume_, std::min(volume_ + kVolumeStep, most))
                       : std::max(volume_ - kVolumeStep, value_range::kKeptVolume.least);
}

void Sound::set(int volume) {
  volume_ = std::clamp(volume, value_range::kKeptVolume.least, value_range::kKeptVolume.most);
  player.setVolume(volume_);
}

bool Sound::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::SetVolume:
      set(static_cast<int>(c.value));
      if (player.playback().muted) player.setMuted(false);  // a volume set is heard
      return true;
    // + and -: up to mpv's highest, as they always went.
    case MenuCommand::StepVolume:
      set(stepped(c.value > 0 ? 1 : -1, value_range::kKeptVolume.most));
      return true;
    case MenuCommand::ToggleMute: player.toggleMute(); return true;
    default: return false;
  }
}

void Sound::update(double now) {
  if (volume_ != settings.volume && !saveAt) saveAt = now + 1;
  if (saveAt && now >= *saveAt) save();
}

void Sound::save() {
  saveAt.reset();
  if (volume_ == settings.volume) return;
  settings.volume = volume_;
  saveSettings(settings);
}
