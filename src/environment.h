#pragma once

#include <string>

// What surrounds a flat screen: nothing (the dark scene), the night sky
// rendered at startup, SteamVR's own look recreated (shaders/aurora.frag):
// light shafts over a horizon and a tiled floor, or Afterglow, our own
// (shaders/afterglow.frag): a calm sky over a dark floor, lit by the
// picture. Persisted by name (settings.cpp); new ones go at the end.
enum class Environment { None, NightSky, SteamVr, Afterglow, ScreeningRoom, Cinema, IndependentCinema, GrandCinema, DriveIn };
constexpr int kEnvironmentCount = 9;

inline const char* environmentName(Environment e) {
  static const char* const names[kEnvironmentCount] = {
      "none", "night_sky", "steamvr", "afterglow", "screening_room", "cinema", "independent_cinema", "grand_cinema", "drive_in"};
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
