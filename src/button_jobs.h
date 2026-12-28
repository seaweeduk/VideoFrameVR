// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "after_video.h"
#include "control_map.h"
#include "menu_command.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>

class Library;
class RunningVideo;
class Sound;
class VideoPlayer;
struct JobInput;
struct PlaybackState;
struct Settings;
struct StreamView;

// What a press of a button's job does, in this order: what it says, then the
// command, as if the menu sent it.
struct JobAction {
  std::string said;          // empty: nothing
  bool showOpacity = false;  // See-through: the opacity's value shows
  GestureValue showRing = GestureValue::Count;  // this value's ring shows (Zoom in, Viewpoint up ...)
  MenuCommand command;       // None: nothing
};

// The buttons' other jobs (controls.h), as the menu's or the strip's
// controls do them, and what they turn back on. Main thread only.
class ButtonJobs {
 public:
  // What else is going on at the press.
  struct Context {
    double now = 0;
    bool photo = false;
    bool slideshow = false;  // a photo's slideshow runs
    bool passthroughAvailable = false;
    bool alphaBlend = false;    // the room can show (XrContext::alphaBlendSupported())
    bool roomReadable = false;  // Passthrough::roomReadable
    bool roomShown = false;     // Passthrough::roomShown()
    bool roomMatched = false;   // Passthrough::matched()
    AfterVideo afterVideo = AfterVideo::Stop;
    bool canStep = true;
    std::shared_ptr<const StreamView> stream;
  };

  ButtonJobs(const VideoPlayer& player, const Sound& sound, RunningVideo& running,
             const Settings& settings, const Library& library)
      : player(player), sound(sound), running(running), settings(settings), library(library) {}

  // A press of a job that has what it needs (JobInfo::needs), by that hand.
  // Frame back and forward, Rating up and down and Delete get only their
  // command: the caller does them.
  JobAction press(Job job, int hand, const Context& context);
  // After the press's command: the switches whose change doesn't show by
  // itself, as they are now; empty for the rest.
  std::string saidAfter(Job job, AfterVideo afterVideo) const;
  // Each frame, before the presses: the running video's see-through, for
  // See-through to go back to.
  void keepSeeThrough();
  // Each frame, after the presses: a held job that changes a value (Zoom in
  // and out, Viewpoint up ...) goes on. The value it changed (its ring
  // shows), else Count.
  GestureValue holdJob(const JobInput& jobs, double now);
  // A zoom is held: it is stored once let go.
  bool zoomHeld() const;

 private:
  const VideoPlayer& player;
  const Sound& sound;
  RunningVideo& running;
  const Settings& settings;
  const Library& library;

  std::string seeThroughKey() const;
  // Parts of press(), each setting what the job says and its command: a job
  // that changes a value while held (false for any other job), Previous and
  // Next chapter, Next audio track and Subtitles, and See-through.
  bool pressHeld(Job job, int hand, double now, JobAction& action);
  void chapterJob(Job job, const PlaybackState& p, JobAction& action) const;
  void trackJob(Job job, const PlaybackState& p, JobAction& action);
  void streamTrackJob(Job job, const StreamView& stream, JobAction& action);
  void seeThroughJob(const Context& context, JobAction& action) const;
  // A held job's value changed `by` (in its units), and that value let go.
  void change(GestureValue value, double by);
  void letGo(GestureValue value);

  // The buttons' Subtitles and Opacity jobs: what they turn back on; the
  // opacity, each video's last see-through value however it was set, for
  // this run (by its library id, else where it is).
  int64_t lastSubtitle = 0;
  uint64_t subtitleLoad = 0;
  struct SavedSubtitle {
    struct File {
      uint64_t load;  // a replacement can reuse the player id for another track
      int64_t id;
    };
    uint64_t generation;
    std::variant<std::string, File> source;
  };
  std::optional<SavedSubtitle> lastStreamSubtitle;
  std::unordered_map<std::string, int> lastSeeThrough;
  std::string seeThroughFile;
  int seeThroughSeen = 100;
  // A job that changes a value held: by which hand, since when, and how far
  // it has gone, on which file.
  struct Hold {
    Job job;
    int hand;
    double start, at;
    std::string file;
  };
  std::optional<Hold> hold;
};
