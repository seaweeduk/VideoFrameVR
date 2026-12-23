// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <nlohmann/json_fwd.hpp>

#include <future>
#include <string>

// What the person chose for SteamVR's own environment in SteamVR's settings
// (Settings, Environment), so that the app's recreation of it
// (Environment::SteamVr) can look like theirs. Each value is SteamVR's
// default unless the settings file holds a usable one; out of SteamVR's
// ranges, it is brought into them.
struct SteamvrEnvironment {
  // SteamVR's Environment Style (environmentMode): 1 Aurora, 0 Image.
  enum class Style { Aurora, Image, Other };
  Style style = Style::Aurora;
  bool homeApp = false;  // SteamVR Home on (enableHomeApp): its own rooms
  // Background (auroraPalette): one of the 24 built in (aurora_palettes.h).
  // A custom palette (1000) isn't supported (look()).
  int palette = 0;
  bool customPalette = false;  // it was a custom one
  float height = 1;  // Height (auroraHeight), 0.5 to 8
  float speed = 1;   // Speed of the light shafts (auroraSpeed), 0.1 to 6
  float hueSpeed = 0;  // Rainbow Speed (auroraHueAnimSpeed): turns a second, 0 to 0.125
  bool contentAware = true;  // Content-Aware Aurora Color (contentAwareAuroraColor)
  // How bright the palette is drawn (auroraColorBrightness, no control in
  // SteamVR's settings): over 0, at most 4.
  float colourBrightness = 0.85f;
  bool fromFile = false;  // a settings file was read

  // Whether its Aurora is what SteamVR shows: not an image, not Home.
  bool aurora() const { return style == Style::Aurora && !homeApp; }
  // What the recreation follows: these, or SteamVR's defaults when it shows
  // something else or a custom palette.
  SteamvrEnvironment look() const { return aurora() && !customPalette ? *this : SteamvrEnvironment{}; }
  // One line for the log, without paths.
  std::string describe() const;
};

// The values in a SteamVR settings file (openvr_paths::readJson): SteamVR's
// defaults for what is missing or unusable, all of them if it isn't JSON.
SteamvrEnvironment steamvrEnvironmentFrom(const nlohmann::json& file);
// The person's SteamVR settings, from the settings folder OpenVR registers
// first (openvr_paths); SteamVR's defaults if there is none. Reads the disk.
SteamvrEnvironment readSteamvrEnvironment();

// Reads them once, on the config queue (queueConfigWork), never writing
// them, and logs what it read; not at all unless SteamVR's look is shown.
// Main thread.
class SteamvrSettings {
 public:
  void start();  // at launch, with SteamVR's look chosen
  // SteamVR's defaults until the read is done (started here if it wasn't).
  // Nonblocking.
  const SteamvrEnvironment& environment();

 private:
  enum class State { Unread, Reading, Read };
  State state_ = State::Unread;
  std::future<SteamvrEnvironment> reading_;
  SteamvrEnvironment environment_;
};
