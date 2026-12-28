// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "setting_commands.h"

#include "control_map.h"
#include "menu_command.h"
#include "menu_view.h"
#include "motion.h"
#include "settings.h"
#include "value_ranges.h"

#include <algorithm>
#include <cmath>
#include <string>

bool applySettingCommand(const MenuCommand& c, Settings& settings) {
  switch (c.type) {
    case MenuCommand::SetAccent:
    case MenuCommand::SetAccentHue:
    case MenuCommand::SetAccentBrightness:
    case MenuCommand::SetAccentSaturation: {
      Accent& accent = settings.accent;
      const int value = static_cast<int>(c.value);
      if (c.type == MenuCommand::SetAccent) accent.preset = std::clamp(value, 0, kAccentCustom);
      else if (c.type == MenuCommand::SetAccentHue) accent.hue = (value % 360 + 360) % 360;
      else if (c.type == MenuCommand::SetAccentBrightness)
        accent.brightness = std::clamp(value, value_range::kPercent.least, value_range::kPercent.most);
      else accent.saturation = std::clamp(value, value_range::kPercent.least, value_range::kPercent.most);
      break;
    }
    case MenuCommand::SetPointerColour:
      settings.pointer.preset = std::clamp(static_cast<int>(c.value), 0, kAccentCustom);
      break;
    case MenuCommand::SetPointerHue:
      settings.pointer.hue = (static_cast<int>(c.value) % 360 + 360) % 360;
      break;
    case MenuCommand::SetPlaybackEnvironment:
      if (!commandInRange(c)) return false;
      if (c.value == -1) settings.playbackEnvironment.reset();
      else settings.playbackEnvironment = static_cast<Environment>(static_cast<int>(c.value));
      saveSettings(settings);
      return true;
    case MenuCommand::SetEnvironment:
      settings.environment = static_cast<Environment>(
          std::clamp(static_cast<int>(c.value), 0, kEnvironmentCount - 1));
      break;
    case MenuCommand::ToggleAdvancedSettings:
      settings.advancedSettings = !settings.advancedSettings;
      break;
    case MenuCommand::StashCard:
      // The menu's "Use Stash?" card, gone for good: dismissed, or used
      // (Settings open where a server is chosen).
      settings.stash.card = false;
      break;
    case MenuCommand::SetKeyboardLayout: {
      const size_t line = c.path.find('\n');
      settings.keyboardLayout = c.path.substr(0, line);
      settings.keyboardOther = line == std::string::npos ? "" : c.path.substr(line + 1);
      break;
    }
    case MenuCommand::ToggleMotion:
      settings.motionEmulation = !settings.motionEmulation;
      break;
    case MenuCommand::SetMotionDistance:
      settings.motionDistance = clampMotionDistance(static_cast<int>(c.value));
      break;
    case MenuCommand::ToggleResume:
      settings.resume = !settings.resume;
      break;
    case MenuCommand::ToggleEndTime:
      settings.showEndTime = !settings.showEndTime;
      break;
    case MenuCommand::SetDownloadsTo:
      settings.downloadsTo = c.path;
      break;
    case MenuCommand::ToggleSeekPreview3d:
      settings.seekPreview3d = !settings.seekPreview3d;
      break;
    case MenuCommand::ToggleThumbnails:
      settings.thumbnails = !settings.thumbnails;
      break;
    case MenuCommand::ToggleHiddenItems:
      settings.showHiddenItems = !settings.showHiddenItems;
      break;
    case MenuCommand::ToggleEyeTrackingClicks:
      settings.eyeTrackingClicks = !settings.eyeTrackingClicks;
      saveSettings(settings);
      break;
    case MenuCommand::SetSkipSeconds:
      settings.skipSeconds = kSkipRange.snap(c.value);
      break;
    case MenuCommand::SetBigSkipSeconds:
      settings.bigSkipSeconds = kBigSkipRange.snap(c.value);
      break;
    case MenuCommand::ToggleVibration:
      settings.vibration = !settings.vibration;
      break;
    case MenuCommand::ToggleControllerModels:
      settings.showControllerModels = !settings.showControllerModels;
      break;
    case MenuCommand::ToggleMenuDepth:
      settings.menuDepth = !settings.menuDepth;
      break;
    case MenuCommand::ToggleMenuTilt:
      settings.menuTilt = !settings.menuTilt;
      break;
    case MenuCommand::SetMenuDistance:
      settings.menuDistance = std::clamp(static_cast<int>(c.value), value_range::kMenuDistance.least,
                                         value_range::kMenuDistance.most);
      break;
    case MenuCommand::SetMenuNearest:
      settings.menuNearest = std::clamp(static_cast<int>(c.value), value_range::kMenuNearest.least,
                                        value_range::kMenuNearest.most);
      break;
    case MenuCommand::ToggleShowWhatsNew:
      settings.showWhatsNew = !settings.showWhatsNew;
      break;
    case MenuCommand::ToggleHeadsetBattery:
      settings.headsetBattery = !settings.headsetBattery;
      break;
    case MenuCommand::ToggleDesktopPreview:
      settings.desktopPreview = !settings.desktopPreview;
      saveSettings(settings);
      return true;
    case MenuCommand::ToggleRemoteControl:  // DeoRemote starts or stops in its update()
      settings.remoteControl = !settings.remoteControl;
      break;
    case MenuCommand::ToggleRelay:  // RelayLink starts or stops in its update()
      settings.relay = !settings.relay;
      saveSettings(settings);
      break;
    case MenuCommand::ToggleRelayUpdates:
      settings.relayUpdates = settings.relayUpdates == RelayUpdates::Automatic
                                  ? RelayUpdates::Manual : RelayUpdates::Automatic;
      break;
    case MenuCommand::ToggleChat:  // ChatTablet shows or hides in its update()
      settings.chat = !settings.chat;
      break;
    case MenuCommand::SetChatTextSize:
      settings.chatTextSize = std::clamp(static_cast<int>(c.value), value_range::kChatTextSize.least,
                                         value_range::kChatTextSize.most);
      break;
    case MenuCommand::SetTwitchMuted:
      if (!commandInRange(c)) return false;
      settings.twitchMuted = static_cast<SkipMode>(c.option);
      break;
    case MenuCommand::ToggleFloatingSubtitles:
      settings.floatingSubtitles = !settings.floatingSubtitles;
      break;
    case MenuCommand::ToggleCurvedSubtitles:
      settings.curvedSubtitles = !settings.curvedSubtitles;
      break;
    case MenuCommand::SetStashSections:
      readServerSetting("filters", c.path, settings.stash);
      break;
    case MenuCommand::SetStashFormat:
      settings.stash.format = static_cast<StashFormat>(static_cast<int>(c.value));
      break;
    case MenuCommand::SetStashScenesSort:
      readServerSetting("scenes_sort", c.path, settings.stash);
      settings.stash.scenesDescending = c.value != 0;
      break;
    case MenuCommand::SetStashPerformersSort:
      readServerSetting("performers_sort", c.path, settings.stash);
      settings.stash.performersDescending = c.value != 0;
      break;
    case MenuCommand::SetStashStudiosSort:
      readServerSetting("studios_sort", c.path, settings.stash);
      settings.stash.studiosDescending = c.value != 0;
      break;
    case MenuCommand::ToggleFreeDecoder:
      settings.freeDecoder = !settings.freeDecoder;
      break;
    default: return false;
  }
  saveSettings(settings);
  return true;
}

bool changeControls(const MenuCommand& c, Settings& settings) {
  switch (c.type) {
    case MenuCommand::SetButtonJob: {
      const ControlSlot slot = ControlSlot::unpack(c.option);
      const int job = static_cast<int>(std::lround(c.value));  // -1 with grip held: none of its own
      if (slot.type == ControllerType::Count || slot.hand > 1 || job >= kJobs) return false;
      ControlMap& map = settings.controls;
      const bool done =
          job < 0 ? slot.grip && map.clearGrip(slot.type, slot.hand, slot.control)
                  : (slot.grip || map.allowed(slot.type, slot.hand, slot.control, static_cast<Job>(job))) &&
                        map.set(slot, static_cast<Job>(job));
      if (!done) return false;
      break;
    }
    case MenuCommand::RestoreButton: {
      const ControlSlot slot = ControlSlot::unpack(c.option);
      const int button = static_cast<int>(std::lround(c.value));
      ControlMap& map = settings.controls;
      if (slot.type == ControllerType::Count || slot.hand > 1 || button < 0 ||
          !map.allowed(slot.type, slot.hand, slot.control, static_cast<Job>(button % kJobs)) ||
          !map.restore(slot.type, slot.hand, slot.control, button))
        return false;
      break;
    }
    case MenuCommand::ResetButtons: {
      const int type = static_cast<int>(std::lround(c.value));
      if (type < 0 || type >= kControllerTypes) return false;
      settings.controls.reset(static_cast<ControllerType>(type));
      settings.gestures.reset(static_cast<ControllerType>(type));
      break;
    }
    case MenuCommand::AddGesture:
    case MenuCommand::ChangeGesture:
    case MenuCommand::RemoveGesture:
    case MenuCommand::RestoreGestures: {
      const bool packed = c.type == MenuCommand::AddGesture || c.type == MenuCommand::ChangeGesture;
      const int type = packed ? c.option >> 17 : c.option;
      if (type < 0 || type >= kControllerTypes) return false;
      const ControllerType t = static_cast<ControllerType>(type);
      const size_t index = static_cast<size_t>(std::max(0L, std::lround(c.value)));
      GestureMap& map = settings.gestures;
      bool done = true;
      if (c.type == MenuCommand::AddGesture) done = map.add(t, Gesture::unpack(c.option & 0x1ffff));
      else if (c.type == MenuCommand::ChangeGesture) done = map.replace(t, index, Gesture::unpack(c.option & 0x1ffff));
      else if (c.type == MenuCommand::RemoveGesture) done = map.remove(t, index);
      else map.read(t, c.path);
      if (!done) return false;
      break;
    }
    default: return false;
  }
  saveSettings(settings);
  return true;
}

void changeScripts(const MenuCommand& c, Settings& settings) {
  ScriptSettings& s = settings.scripts;
  const int value = static_cast<int>(std::lround(c.value));
  if (c.type == MenuCommand::ToggleScripts) {
    s.enabled = !s.enabled;
  } else if (c.type == MenuCommand::SetScriptAddress) {
    const size_t first = c.path.find_first_not_of(" \t");
    s.address = first == std::string::npos
                    ? std::string()
                    : c.path.substr(first, c.path.find_last_not_of(" \t") - first + 1);
  } else if (c.type == MenuCommand::SetScriptOffset) {
    s.offsetMs = std::clamp(value, value_range::kScriptOffset.least, value_range::kScriptOffset.most);
  } else if (c.type == MenuCommand::SetScriptRangeLow) {
    // The other end keeps its distance.
    s.rangeLow = std::clamp(value, value_range::kScriptStroke.least, value_range::kScriptStroke.most - kScriptRangeGap);
    s.rangeHigh = std::max(s.rangeHigh, s.rangeLow + kScriptRangeGap);
  } else {
    s.rangeHigh = std::clamp(value, kScriptRangeGap, value_range::kScriptStroke.most);
    s.rangeLow = std::min(s.rangeLow, s.rangeHigh - kScriptRangeGap);
  }
  saveSettings(settings);
}

void fillSettings(MenuView& view, const Settings& settings) {
  view.scripts = settings.scripts;
  view.accent = settings.accent;
  view.pointerColour = settings.pointer.preset;
  view.pointerHue = settings.pointer.hue;
  view.floatingSubtitles = settings.floatingSubtitles;
  view.curvedSubtitles = settings.curvedSubtitles;
  view.eyeTrackingClicks = settings.eyeTrackingClicks;
  view.environment = static_cast<int>(settings.environment);
  view.playbackEnvironment = settings.playbackEnvironment ? static_cast<int>(*settings.playbackEnvironment) : -1;
  view.subtitleSize = settings.subtitleSize;
  view.subtitleRaise = settings.subtitleRaise;
  view.subtitleDistance = settings.subtitleDistance;
  view.advancedSettings = settings.advancedSettings;
  view.motionEmulation = settings.motionEmulation;
  view.motionDistance = settings.motionDistance;
  view.resume = settings.resume;
  view.showEndTime = settings.showEndTime;
  view.freeDecoder = settings.freeDecoder;
  view.downloadsTo = settings.downloadsTo;
  view.seekPreview = settings.seekPreview;
  view.seekPreview3d = settings.seekPreview3d;
  view.thumbnails = settings.thumbnails;
  view.showHiddenItems = settings.showHiddenItems;
  view.vibration = settings.vibration;
  view.showControllerModels = settings.showControllerModels;
  view.headsetBattery = settings.headsetBattery;
  view.menuDepth = settings.menuDepth;
  view.menuNearest = settings.menuNearest;
  view.menuDistance = settings.menuDistance;
  view.menuTilt = settings.menuTilt;
  view.remoteControl = settings.remoteControl;
  view.relay = settings.relay;
  view.relayAutoUpdate = settings.relayUpdates == RelayUpdates::Automatic;
  view.twitchMuted = settings.twitchMuted;
  view.chatTextSize = settings.chatTextSize;
  view.sponsorBlock = settings.sponsorBlock;
  view.controls.map = &settings.controls;
  view.controls.gestures = &settings.gestures;
  view.controls.skipSeconds = settings.skipSeconds;
  view.controls.bigSkipSeconds = settings.bigSkipSeconds;
  view.showWhatsNew = settings.showWhatsNew;
}
