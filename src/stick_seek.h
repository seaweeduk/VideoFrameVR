// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "vr_input.h"

#include <functional>

struct MenuPanels;
struct PlaybackState;
class VideoPlayer;

// The stick's seeks stop this far before the end: a seek into it would end
// the video (and open the menu).
constexpr double kSeekEndMargin = 5.0;

// Either stick sideways, or the arrow keys, seek (HeldSeek): a tap jumps, a
// hold pauses the video and shows the strip while its target moves on, and
// the video goes there when it lets go. Also the Scrub gesture's picture,
// which follows its target as a hold's does.
class StickSeek {
 public:
  // What else is going on this frame.
  struct Frame {
    double now = 0;
    bool seekable = false;     // a video is open, not a photo
    bool sticksTaken = false;  // typing, or a stick steps a value: no stick seeks
    bool stickTaken[2] = {};   // that hand's stick sideways moves the viewpoint
    bool backKey = false, forwardKey = false;  // the arrow keys held down
    int skipSeconds = 10;      // Skip's length, a stick's tap
    bool headValid = false;
    const Vec3* headPos = nullptr;
    const Mat4* menuAt = nullptr;  // where the menu opens (menuFrame): a hold's strip goes there
  };

  StickSeek(VideoPlayer& player, MenuPanels& panel) : player(player), panel(panel) {}

  // A pulse on a controller; set once, before the frames.
  std::function<void(int hand, float amplitude, double seconds)> buzz;

  // Each frame. True if a seek of the user's started.
  bool update(const ControllerState& input, const Frame& frame);
  // Ends a seek at once, sending nothing. With Resume::Yes, a video a hold
  // paused plays on; with No (another video, or none) it is left paused.
  enum class Resume { No, Yes };
  void cancel(Resume resume);
  // Play or pause during a hold, which has the video paused: whether it plays
  // on afterwards. False without one.
  bool togglePause();

  // The input is down.
  bool active() const { return heldSeek.active(); }
  // A hold goes on, or the video isn't yet where it let go.
  bool held() const { return stage == Stage::Holding || stage == Stage::Landing; }
  bool pausedForSeek() const { return heldSeekPlaysOn; }
  // The playback the strip shows: while held(), where it goes.
  void fill(PlaybackState& shown) const;
  // The strip placed for a hold, the menu closed, still shown.
  bool stripShown(double now) const { return heldSeekBar && (heldSeek.holding() || now < heldSeekBarUntil); }

  // The Scrub gesture (GestureInput::Host): where it takes the video.
  void beginScrub(double now);
  void endScrub(bool released);
  void scrubTo(double target) { scrub.target = target; }
  double scrubValue() const;
  // Each frame, after the gestures: the picture follows a scrub.
  void followScrub(double now);

 private:
  VideoPlayer& player;
  MenuPanels& panel;

  // Scrub: off, or where it takes the video, and the last picture shown on
  // the way there (its target, when sent), as the stick's held seek;
  // Sent once a picture went on the way.
  struct Scrub {
    enum class Stage { Off, On, Sent } stage = Stage::Off;
    double from = 0, target = 0, picture = 0, pictureAt = 0;
  } scrub;
  // The stick's seek (HeldSeek): not down; a tap so far; a hold, the strip
  // showing where it goes; let go, the strip at where it let go until the
  // video is there (also while a tap after it is down).
  enum class Stage { Idle, Pressed, Holding, Landing };
  Stage stage = Stage::Idle;
  HeldSeek heldSeek;
  double heldSeekFrom = 0, heldSeekTarget = 0;
  bool heldSeekPlaysOn = false;  // Holding: the video, paused meanwhile, plays on as it ends
  bool heldSeekBar = false;  // the strip placed for it, the menu closed
  double heldSeekPicture = 0, heldSeekPictureAt = 0;  // the last picture's target, when sent
  double heldSeekBarUntil = 0;  // ... shown after the stick let go
  // Driven by a stick (not the arrow keys), it buzzes that hand: a tick each
  // 10 s it goes, at most 8 a second, and a bump at the start or the end.
  bool heldSeekStick = false, heldSeekAtLimit = false;
  int heldSeekHand = 1;  // the stick's
  double heldSeekTens = 0, heldSeekTickAt = 0;
};
