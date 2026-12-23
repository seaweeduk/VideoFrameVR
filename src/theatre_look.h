// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// SteamVR's look turning to its theatre look while a flat picture shows, and
// back (aurora.h): SteamVR's change between its ordinary room and its
// theatre, with its timing. The room's brightness B goes from where it is
// to 0 over 3 s on the way in and back to 1 over 1.5 s on the way out,
// eased; the picture's share of the room's colours goes evenly from 0 to 1
// in the same time, eased where it is read.
class TheatreLook {
 public:
  // Each frame; `wanted`: a flat picture shows in SteamVR's look. `now`:
  // seconds.
  void update(bool wanted, double now);
  // Straight to the ordinary look (SteamVR's look not shown).
  void reset();

  float brightness() const { return brightness_; }  // B: 1 ordinary, 0 theatre
  // The picture's share of the room's colours, 0 to 1, eased.
  float content() const;
  bool off() const { return phase_ == Phase::Off; }

 private:
  // Ordinary; turning to the theatre look; in it; turning back.
  enum class Phase { Off, Entering, On, Leaving };
  void start(Phase phase, double now);

  Phase phase_ = Phase::Off;
  double startedAt_ = 0;
  // Where the turn started, and where it is.
  float fromBrightness_ = 1, fromShare_ = 0;
  float brightness_ = 1, share_ = 0;
};
