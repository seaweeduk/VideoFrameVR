// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "bars_follow.h"
#include "flat_screen.h"
#include "video_check.h"

#include <cstdint>
#include <optional>
#include <string>

class BarsProbe;
class Library;
class RunningVideo;
class VideoPlayer;
struct MenuCommand;
struct MenuView;
struct Settings;

// Hide black bars: the bars encoded around a flat mono video's picture
// (bars_check.h) are left out of what the flat screen shows. Once per
// video, a check of its keyframes finds them, and the answer is stored with
// it; a video with bars then shows its shown part without them from its
// first frame. While it plays, BarsProbe looks at each new frame: a frame
// with something in a bar shows the whole video frame at once, and twelve in
// a row with black bars hide them again (bars_follow.h). Anything but flat
// mono video, a photo, or the switch off: nothing runs. Main thread only.
class PictureBars {
 public:
  PictureBars(Settings& settings, Library& library, RunningVideo& running, VideoPlayer& player,
              BarsProbe& probe)
      : settings(settings), library(library), running(running), player(player), probe(probe) {}
  PictureBars(const PictureBars&) = delete;
  PictureBars& operator=(const PictureBars&) = delete;
  ~PictureBars();

  // Each frame, before the shown part is worked out.
  struct Input {
    double now;            // glfwGetTime()
    uint64_t opening;      // VideoPlayer::loadCount(): a new one is a new opening
    bool settled;          // PlaybackSession::settled()
    bool formatPending;    // PlaybackSession::formatPending()
    bool live;             // PlaybackSession::live()
  };
  // Also takes the probe's answers: before VideoPlayer::showRendered().
  void update(const Input& in);
  // Right after each VideoPlayer::render(): the probe looks at a new frame.
  void look();
  // What of the open video's frame the flat screen shows: a picture
  // `aspect` times as wide as high (one eye's), without its bars while
  // they are hidden.
  ShownPart shown(float aspect) const;
  // The switch's command; false for any other.
  bool handle(const MenuCommand& c);
  void fill(MenuView& view) const;

 private:
  // The open video's: just opened (not settled, or nothing to do), its
  // check due at checkAt, the check running, no answer this time (a
  // partial download, or a video the check couldn't read), no bars, bars
  // hidden, or the whole video frame shown although it has bars.
  enum class Stage { Opening, Waiting, Checking, NoAnswer, NoBars, Hidden, Whole };
  // What the probe did for the open video, for the line at its close.
  struct Counts {
    uint64_t looked = 0;   // frames submitted
    uint64_t skipped = 0;  // new frames not looked at (no slot free, the probe failed, not followed)
    uint64_t notYet = 0;   // looks put off a loop iteration: the frame's conversion still running
    uint64_t inTime = 0;   // answers taken before their frame was first shown
    uint64_t late = 0;     // ... after
    uint64_t dropped = 0;  // stale (another generation) or not newer
    uint64_t failed = 0;   // readbacks
    uint64_t shownCut = 0;  // headset frames a frame with something in a bar was shown cut
    uint64_t wholes = 0, hiddenAgain = 0;
  };

  // The switch is on and the open video is flat and mono, not a photo.
  bool applies() const;
  // Its bars are hidden or shown whole: the probe looks.
  bool following() const { return stage == Stage::Hidden || stage == Stage::Whole; }
  // The stored answer is for the frame as decoded now: of its size, not
  // turned by the display. Otherwise the whole video frame, and no look.
  bool fits() const;
  // Transitions. Back to Opening, a running check cancelled: nothing
  // applies, or another opening.
  void forget();
  // Opening, settled: the stored answer, else the check, 2 s on; none for
  // a partial download or a live stream.
  void settle(double now, bool live);
  // The input the check can read, or null for a transcode.
  const std::string* checkPath() const;
  // Waiting: the check starts.
  void startCheck();
  // Checking: its answer, or none.
  void answered(const BarsCheck& bars);
  void unanswered();
  // The video's stored answer: its bars hidden, or none.
  void fromAnswer(const BarsCheck& bars);
  // A finished check, kept for its video.
  void collect();
  // Hidden: a frame with something in a bar shows the whole video frame.
  // `late`: headset frames that frame was shown cut.
  void showWhole(uint64_t frame, bool inTime, uint64_t late);
  // Whole: black bars for twelve frames in a row (`why`); or a seek.
  void hideAgain(const char* why);
  // Hidden or Whole: the probe can't tell what this frame shows (`why`): the
  // whole video frame, until twelve frames in a row with black bars hide
  // them again.
  void unread(const char* why);

  // Answers to earlier looks are stale from now on.
  void newGeneration();
  // The probe's answers; stale ones dropped.
  void takeAnswers(double now);
  // The close line, once the probe looked.
  void report();

  Settings& settings;
  Library& library;
  RunningVideo& running;
  VideoPlayer& player;
  BarsProbe& probe;
  VideoCheck check;
  BarsCheck active;  // in the playing frame's pixels
  Stage stage = Stage::Opening;
  uint64_t opening = 0;
  double checkAt = 0;  // glfwGetTime()

  // Following. Answers of another generation are stale: raised by leaving
  // Hidden or Whole, a seek and a failed readback.
  uint64_t generation = 0;
  uint64_t seeks = 0;         // VideoPlayer::seekCount() as last seen
  uint64_t iteration = 0;     // update()s, a loop iteration each
  uint64_t lastLooked = 0;    // the newest frame number looked at in this generation
  uint64_t lastAnswered = 0;  // ... and answered
  int run = 0;                // nextShown()'s: frames in a row with black bars
  std::optional<double> barsSince;  // Whole: when the run of frames with black bars began
  Counts counts;
};
