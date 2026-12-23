// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <sys/types.h>

#include <array>

// "Learned eye tracking": what the menu shows SteamVR's eye tracking of
// where the eyes are, as its own dashboard does. SteamVR fits its
// calibration to it, for this app and every other.
//
// A click: the eyes are taken to be on the pointer's dot at a quick click
// on a button. A look: the eyes rest on a button at the menu's distance.
// Both go only while SteamVR's gaze is already on the dot: people often
// click without looking, and a click the eyes were elsewhere for swings
// the fit (in SteamVR's log one in five clicks that its gaze was 8° or
// more from was followed by a runaway fit, one in sixty of the others).
//
// Clicks go only to a tracker whose fit has looks to go by
// (GazeGuard::panelLooks()): a new tracker's fit swings with each click
// until then. Looks go to any tracker; a new one has no others while the
// dashboard stays closed.
//
// Sent from a process of its own (eye_server.h), running while the setting
// is on.
class EyeEvidence {
 public:
  EyeEvidence() = default;
  EyeEvidence(const EyeEvidence&) = delete;
  EyeEvidence& operator=(const EyeEvidence&) = delete;
  ~EyeEvidence();

  struct Input {
    double now = 0;        // seconds
    bool enabled = false;  // the setting on where the runtime offers eye gaze
    int trackerLooks = 0;  // GazeGuard::panelLooks()
    bool pointing = false;  // the pointer is on the menu, the head pose known
    // The rest in head axes (+x right, +y up, -z ahead), metres from the head.
    Vec3 dot;               // the pointer's dot
    bool onButton = false;  // ... on a button
    // Degrees from the dot to the nearest edge of the panel it is on: what
    // is nearer the dot than this is the menu, nothing behind it. 0 on the
    // strip (too low for it to matter) and where the menu can be seen
    // through.
    float inside = 0;
    bool gazeTracked = false;  // SteamVR's gaze, measured this frame
    Vec3 gazeOrigin, gazeDirection;
    bool pressed = false;  // the trigger went down on a button this frame
    bool held = false;     // the trigger is down
    bool dragged = false;  // ... and the menu took it as a drag
  };
  // Each frame the menu is updated.
  void update(const Input& in);

 private:
  // The process that sends them.
  enum class Sender {
    Off,      // the setting is off
    Running,  // started, its socket open
    Ended,    // it ended or didn't start (no SteamVR eye tracking that takes them): until
              // the setting is turned on again
  };
  // The click being watched.
  enum class Press {
    None,
    Down,  // a clean press: sent if let go soon enough, where it went down
  };
  // The pointer on the menu, a frame.
  struct Sample {
    double at = -1;
    Vec3 dot;
    bool looked = false;    // the gaze within kLook of the dot
    bool hovering = false;  // on a button, the trigger up
  };

  void follow(bool enabled, double now);
  void start(double now);
  void stop();
  bool rested(double now, double seconds, Vec3 place, bool hovering) const;
  void watchPress(const Input& in);
  void sendLook(const Input& in);
  void send(const char* line);

  Sender sender_ = Sender::Off;
  int socket_ = -1;
  pid_t child_ = -1;
  double checkedAt_ = 0;

  Press press_ = Press::None;
  double downAt_ = 0;
  unsigned long long downStamp_ = 0;  // CLOCK_MONOTONIC_RAW ns, as SteamVR's clicks carry
  Vec3 downDot_;
  Vec3 clickDot_;         // the last click sent: its dot; zero before the first
  double lookAt_ = -1e9;  // the last look sent
  Vec3 lookDot_;          // ... and its dot; zero before the first
  std::array<Sample, 64> samples_{};  // since the pointer came to the menu, newest at next_ - 1
  size_t next_ = 0, held_ = 0;        // ... and how many of them, up to its size
};
