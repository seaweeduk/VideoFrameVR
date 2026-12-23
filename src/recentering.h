// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <variant>

// Where "front" is: the head's place and heading the video is shown from
// (the screen's anchor), set at start and again as setup ends, and whenever
// the user recenters, at once or after the menu's countdown.
class Recentering {
 public:
  // R, a button's Recenter or the control socket: recenter at once (a
  // countdown under way ends).
  void askNow();
  // The menu's Recenter: in two seconds, to look where "front" should be.
  void askAfterCountdown(double now);
  // As setup ends: the anchor is set again, keeping the video's saved
  // origin.
  void anchorAgain();

  // Each frame (trackHead), before take(): true as the countdown ends, so
  // the controllers buzz.
  bool update(double now);
  // A recenter asked for also puts the video's origin back ("Centered");
  // the anchor alone keeps it.
  enum class Due { Anchor, Recenter };
  // With the head tracked: what is due, taken. An asked recenter waits
  // while setup runs; setup takes it as a bring (takeBring()).
  std::optional<Due> take(bool setupRunning);
  // While setup runs: an asked recenter brings its panel instead, taken.
  bool takeBring();
  // When the countdown ends; none while there is none.
  std::optional<double> countdownEnds() const;

 private:
  // Nothing asked; counting down to `until`; a recenter asked for.
  struct Idle {};
  struct CountingDown {
    double until;
  };
  struct Asked {};
  std::variant<Idle, CountingDown, Asked> request_;
  // Apart from the request: the anchor is set on the first tracked frame
  // whatever was asked meanwhile, and setup spends an asked one as a bring.
  bool anchorDue_ = true;
};
