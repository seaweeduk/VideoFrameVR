#include "sound.h"

#include "menu_command.h"
#include "menu_view.h"
#include "playback_state.h"
#include "settings.h"
#include "value_ranges.h"
#include "video_player.h"

#include <algorithm>

void Sound::start() {
  offsetMs_ = settings.audioOffsetMs;
  player.setAudioOffset(offsetMs_);
  set(settings.volume);
}

int Sound::most() const { return value_range::maxVolumeChoice(settings.maxVolume); }

int Sound::stepped(int direction) const {
  using value_range::kVolumeStep;
  return direction > 0 ? std::max(volume_, std::min(volume_ + kVolumeStep, most()))
                       : std::max(volume_ - kVolumeStep, value_range::kVolume.least);
}

void Sound::set(int volume) {
  volume_ = std::clamp(volume, value_range::kVolume.least, most());
  player.setVolume(volume_);
}

bool Sound::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::SetVolume:
      set(static_cast<int>(c.value));
      if (player.playback().muted) player.setMuted(false);  // a volume set is heard
      return true;
    case MenuCommand::StepVolume: set(stepped(c.value > 0 ? 1 : -1)); return true;
    case MenuCommand::ToggleMute: player.toggleMute(); return true;
    case MenuCommand::SetMaxVolume:
      settings.maxVolume = value_range::maxVolumeChoice(static_cast<int>(c.value));
      saveSettings(settings);
      if (volume_ > most()) set(most());
      return true;
    case MenuCommand::SetAudioOffset:
      offsetMs_ = std::clamp(static_cast<int>(c.value), value_range::kAudioOffset.least,
                             value_range::kAudioOffset.most);
      player.setAudioOffset(offsetMs_);
      return true;
    default: return false;
  }
}

void Sound::update(double now) {
  if ((volume_ != settings.volume || offsetMs_ != settings.audioOffsetMs) && !saveAt) saveAt = now + 1;
  if (saveAt && now >= *saveAt) save();
}

void Sound::save() {
  saveAt.reset();
  if (volume_ == settings.volume && offsetMs_ == settings.audioOffsetMs) return;
  settings.volume = volume_;
  settings.audioOffsetMs = offsetMs_;
  saveSettings(settings);
}

void Sound::fill(MenuView& view) const {
  view.maxVolume = most();
  view.audioOffsetMs = offsetMs_;
}
