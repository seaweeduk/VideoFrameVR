// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// What surrounds a flat screen: nothing (the dark scene), the night sky
// rendered at startup, SteamVR's own look recreated (shaders/aurora.frag):
// light shafts over a horizon and a tiled floor, or Afterglow, our own
// (shaders/afterglow.frag): a calm sky over a dark floor, lit by the
// picture. Persisted by name (settings.cpp); new ones go at the end.
enum class Environment { None, NightSky, SteamVr, Afterglow, ScreeningRoom, Cinema, IndependentCinema, GrandCinema, DriveIn, Hills, SnowLodge, SpaceStation, Treehouse };
constexpr int kEnvironmentCount = 13;

inline const char* environmentName(Environment e) {
  static const char* const names[kEnvironmentCount] = {
      "none", "night_sky", "steamvr", "afterglow", "screening_room", "cinema", "independent_cinema", "grand_cinema", "drive_in", "hills",
      "snow_lodge", "station", "treehouse"};
  return names[static_cast<int>(e)];
}

inline bool parseEnvironment(const std::string& name, Environment& e) {
  for (int i = 0; i < kEnvironmentCount; ++i) {
    if (name == environmentName(static_cast<Environment>(i))) {
      e = static_cast<Environment>(i);
      return true;
    }
  }
  return false;
}

// Mesh environments start at ScreeningRoom. Checking a choice must not
// unpack its asset on the thread handling input.
inline bool hasRoom(Environment e) { return e >= Environment::ScreeningRoom; }

// The two looks a session can switch between without a settings change.
struct Environments {
  Environment browsing = Environment::None;
  Environment playback = Environment::None;

  bool contains(Environment e) const { return e == browsing || e == playback; }
  bool operator==(const Environments& other) const {
    return browsing == other.browsing && playback == other.playback;
  }
};
