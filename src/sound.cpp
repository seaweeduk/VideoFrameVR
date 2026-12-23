// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "sound.h"

#include "menu_command.h"
#include "menu_view.h"
#include "playback_state.h"
#include "settings.h"
#include "spatial_acoustics.h"
#include "value_ranges.h"
#include "video_player.h"

#include <algorithm>

void Sound::start() {
  width_ = settings.soundstageWidth;
  // Earlier profiles used strength zero for off.
  if (!settings.roomEffect) {
    settings.roomReflections = false;
    settings.roomEffect = 50;
  }
  effect_ = settings.roomEffect;
  surroundDb_ = settings.surroundDb;
  lfeDb_ = settings.lfeDb;
  appliedMs_ = offsetMs_ = settings.audioOffsetMs;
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
      return true;
    case MenuCommand::ToggleSpatialAudio:
      if (player.spatialAvailable()) {
        settings.spatialAudio = !settings.spatialAudio;
        saveSettings(settings);
      }
      return true;
    case MenuCommand::SetSoundstageWidth:
      width_ = std::clamp(static_cast<int>(c.value), value_range::kSoundstageWidth.least,
                          value_range::kSoundstageWidth.most);
      return true;
    case MenuCommand::SetRoomEffect:
      if (c.value > 0)
        effect_ = std::clamp(static_cast<int>(c.value), value_range::kReflectionStrength.least,
                             value_range::kReflectionStrength.most);
      if (settings.roomReflections != (c.value > 0)) {
        settings.roomReflections = c.value > 0;
        saveSettings(settings);
      }
      return true;
    case MenuCommand::ToggleRoomReflections:
      settings.roomReflections = !settings.roomReflections;
      saveSettings(settings);
      return true;
    case MenuCommand::ToggleReduceLoud:
      settings.reduceLoud = !settings.reduceLoud;
      saveSettings(settings);
      return true;
    case MenuCommand::SetDialogueBoost:
      settings.dialogueBoost = std::clamp(static_cast<int>(c.value), value_range::kDialogueBoost.least,
                                         value_range::kDialogueBoost.most);
      saveSettings(settings);
      return true;
    case MenuCommand::SetSurroundLevel: case MenuCommand::SetLfeLevel: {
      int& db = c.type == MenuCommand::SetSurroundLevel ? surroundDb_ : lfeDb_;
      db = std::clamp(static_cast<int>(c.value), value_range::kChannelLevel.least,
                      value_range::kChannelLevel.most);
      return true;
    }
    default: return false;
  }
}

void Sound::listen(const Listener& listener, const VideoSettings& video) {
  const int ms = offsetMs_ + video.audioTrimMs;
  if (appliedMs_ != ms) {
    player.setAudioOffset(ms);
    appliedMs_ = ms;
  }
  if (!settings.spatialAudio || !listener.flatVideo || !player.spatialAvailable()) {
    if (output_ == Output::Spatial) {
      player.setSpatialAudio(false);
      output_ = Output::Ordinary;
    }
    return;
  }
  if (!listener.tracked) return;  // Keep the last valid orientation.
  if (environment_ != listener.environment || seat_ != listener.seat) {
    environment_ = listener.environment;
    seat_ = listener.seat;
    acoustics_ = acousticSeat(environment_, seat_);
  }
  // Peek hides the room, but the picture and speakers stay mounted.
  const bool reflect = listener.roomVisible && settings.roomReflections;
  auto pose = spatialPose(listener, acoustics_, width_, reflect ? effect_ : 0);
  pose.dialogueDb = video.dialogueBoost.value_or(settings.dialogueBoost) * value_range::kDialogueStepDb;
  pose.reduceLoud = video.reduceLoud.value_or(settings.reduceLoud);
  pose.surroundDb = surroundDb_;
  pose.lfeDb = lfeDb_;
  player.spatialScene().publish(pose);
  if (output_ == Output::Ordinary) {
    player.setSpatialAudio(true);
    output_ = Output::Spatial;
  }
}

void Sound::update(double now) {
  if (!saveAt && (volume_ != settings.volume || offsetMs_ != settings.audioOffsetMs ||
                  width_ != settings.soundstageWidth || effect_ != settings.roomEffect ||
                  surroundDb_ != settings.surroundDb || lfeDb_ != settings.lfeDb))
    saveAt = now + 1;
  if (saveAt && now >= *saveAt) save();
}

void Sound::save() {
  saveAt.reset();
  if (volume_ == settings.volume && offsetMs_ == settings.audioOffsetMs &&
      width_ == settings.soundstageWidth && effect_ == settings.roomEffect &&
      surroundDb_ == settings.surroundDb && lfeDb_ == settings.lfeDb) return;
  settings.surroundDb = surroundDb_;
  settings.lfeDb = lfeDb_;
  settings.soundstageWidth = width_;
  settings.roomEffect = effect_;
  settings.volume = volume_;
  settings.audioOffsetMs = offsetMs_;
  saveSettings(settings);
}

void Sound::fill(MenuView& view) const {
  view.maxVolume = most();
  view.audioOffsetMs = offsetMs_;
  view.spatialActive = player.spatialActive();
  view.spatialAudio = player.spatialAvailable() ? std::optional{settings.spatialAudio} : std::nullopt;
  view.spatialBypassed = settings.spatialAudio && (!view.spatialAudio || player.spatialUnsupportedTrack());
  view.soundstageWidth = width_;
  view.roomEffect = effect_;
  view.roomReflections = settings.roomReflections;
  view.dialogueBoost = settings.dialogueBoost;
  view.reduceLoud = settings.reduceLoud;
  view.surroundDb = surroundDb_;
  view.lfeDb = lfeDb_;
}
