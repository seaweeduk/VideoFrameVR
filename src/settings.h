// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "accent.h"
#include "after_video.h"
#include "anti_shimmer.h"
#include "control_map.h"
#include "environment.h"
#include "flat_screen.h"
#include "focus_settings.h"
#include "foveation_level.h"
#include "performance_preset.h"
#include "script_player.h"
#include "sponsorblock.h"
#include "stash_settings.h"
#include "title_timeline.h"
#include "video_section.h"

#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

enum class RelayUpdates { Unasked, Manual, Automatic };

// User preferences, kept in settings.conf in configDir().
struct Settings {
  // The plain settings, each declared with its line in settings.conf
  // (settings_list.h); those written by hand follow.
#define SETTING(type, field, key, init, codec) type field = init;
#define FRAME_SETTING(type, field, key, init, frameInit, codec) type field = init;
#define SETTING_LINES(writer)
#include "settings_list.h"
#undef SETTING
#undef FRAME_SETTING
#undef SETTING_LINES
  Accent accent;                  // the menu's colour
  PointerColour pointer;          // the pointer's
  std::string roomSeat[kEnvironmentCount];  // stable seat id per room, empty for its first seat
  VideoSection videoSection = VideoSection::Display;
  // Eye images (video and menus), percent of what 1× is (eye_resolution.h),
  // applied while running; 0 = not settled yet (settleEyeResolution).
  int videoResolution = 0;
  int videoResolutionPixels = 0;  // Frame: exact stop; percent kept for older builds
  int legacyRenderScale = 0;      // render_scale of older versions: percent of SteamVR's recommended size
  bool resolutionNotice = false;  // Frame: say that 1× now means the panel, until the size is changed
  FoveationLevel foveation = FoveationLevel::High;  // Frame: the eye images' (foveation.h)
  bool showFoveation = false;
  int sharpBins = kDefaultSharpBins;
  bool foveationRing = kDefaultFoveationRing;
  int foveationOutside = 4;
  // Frame: Hz, SteamVR's for this app (refresh_rate.h), read from it at start.
  int refreshRate = 120;
  // The performance preset the settings above match (presets.h), named in
  // settings.conf; a profile from before presets reads as Custom.
  PerformancePreset performancePreset = PerformancePreset::Custom;
  FocusSettings focus;            // stereo focus of videos without their own
  FocusPreferences focusPrefs;
  AfterVideo afterVideo = AfterVideo::Next;  // Stop or Next
  SponsorSettings sponsorBlock;
  int appLockWrongTries = 0;      // the wrong app lock PINs in a row (app_lock.h)
  // What the app lock hides instead of locking the whole app; none: the
  // whole app. Each a path, a computer's root or a service's id, and what
  // else it goes by: a path without links or with the computer's name, a
  // service's name.
  struct LockedSource {
    std::string id, also;
  };
  std::vector<LockedSource> lockedSources;
  int maxVolume = 100;            // the highest the volume goes, percent (kMaxVolumes)
  // The flat screen of videos without their own size: the last one set.
  ScreenSize screen;
  // The optional media server (stash_settings.h): the setup in use, Stash's
  // or another kind's, and the other kinds' as they were left.
  StashSettings stash;
  std::vector<StashSettings> otherServers;
  ScriptSettings scripts;  // funscripts played on a device through Intiface (script_player.h)
  ControlMap controls;     // what each controller type's buttons do (control_map.h)
  GestureMap gestures;     // ... and its gestures
  // The controller type last in use: Settings' Controls shows it while
  // none is on (Count: none yet).
  ControllerType controllersSeen = ControllerType::Count;

  Environment environmentFor(bool picture) const {
    return picture ? playbackEnvironment.value_or(environment) : environment;
  }
  Environments environments() const { return {environment, environmentFor(true)}; }
};

// The defaults; on the Frame (platform.h) what suits its hardware.
// settings.conf keeps only what differs from them.
Settings defaultSettings();
Settings loadSettings();
// Written on the config queue, at most twice a second: saves made meanwhile
// are written together, the newest last.
void saveSettings(const Settings& settings);
// While held (--first-run's setup), saveSettings() writes nothing, and
// Stash's sync keeps no local copy (stash_sync.cpp).
void holdSettings(bool hold);
bool settingsHeld();

// settings.conf's lines of only `keys`, and such lines read into `settings`,
// other keys ignored (presets.h).
std::string settingLines(const Settings& settings, const std::vector<std::string>& keys);
void readSettingLines(std::istream& in, const std::vector<std::string>& keys, Settings& settings);
