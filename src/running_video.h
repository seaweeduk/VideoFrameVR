// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "environment.h"
#include "flat_screen.h"
#include "video_format.h"
#include "video_memory.h"

#include <functional>
#include <optional>
#include <string>

class Library;
class Passthrough;
class VideoPlayer;
struct MenuCommand;
struct MenuView;
struct Settings;

void printFormat(const VideoFormat& f, const char* reason);

// The running video: its file, format, screen and what is remembered about
// it, and the changes to it and to Sharpen that are stored a moment later
// rather than at every step. Main thread only.
class RunningVideo {
 public:
  // The screen as the settings keep it, also before a file opens.
  RunningVideo(VideoPlayer& player, Settings& settings, Library& library);

  std::string currentFile;
  std::string streamOshash;  // a Stash stream playing: its file's oshash as opened
  ScreenPlacement screen;  // movable screen, kept while a room supplies its own
  VideoFormat format;
  VideoSettings video;  // what is remembered about the running video
  // Settings (VideoSettings::Part) of the running video changed in a run of
  // small steps (a slider, a held stick, a drag), stored at glfwGetTime()
  // saveAt; none while none wait.
  unsigned unsavedParts = 0;
  std::optional<double> saveAt;
  bool togglePassthrough = false;  // asked for: applyPassthroughToggle() does it
  bool flipVideo = false;

  // After a covered setting changes: the preset they now match, else
  // Custom; set once, before the frames.
  std::function<void()> matchPreset;

  void zoomBy(double percent);
  // A held zoom let go: in whole percents, as the slider sets it; stored soon.
  void zoomLetGo();
  // The viewpoint moved by `radii` along `axis`, or put at `radii` on it,
  // within its range; stored soon.
  void moveViewpoint(ViewAxis axis, float radii);
  void setViewpoint(ViewAxis axis, float radii);
  // Stores these parts (VideoSettings::Part) of the running video's
  // settings: only what the user changed, so the rest of a record still
  // being found stays as it is.
  void storeVideo(unsigned parts);
  // Stores these parts soon, with whatever else changes meanwhile: at most
  // twice a second while they keep changing.
  void storeVideoSoon(unsigned parts);
  // Stores what storeVideoSoon() still holds back.
  void saveUnsaved();
  // The choices ready to draw. Keep the old mount and controls together
  // until the replacement is ready, even when passthrough hides the room.
  Environments environments;
  void recenter(Vec3 head, const Mat4& frame, bool keepFlat);
  void selectScreen(bool surround);
  bool fixedScreen(bool pictureOpen) const;
  // The flat screen's size was changed: for all videos.
  void keepScreenSize();
  // The flat screen raised by `meters` (lowered if negative), within its
  // range; kept for all videos.
  void raiseScreen(float meters);
  // Puts the running video's remembered settings into effect.
  void applyVideoSettings();
  // At once, also while a slider is held (mpv takes them asynchronously,
  // direct frames recompute their colour matrix); stored soon, not per step.
  void applyPicture(unsigned parts);
  // Sharpen changed in a run of steps (its slider, a twist): matched and
  // saved half a second after the first, at most twice a second.
  void keepSharpenSoon();
  void keepSharpen();
  // Each frame: what is due to be stored. `zoomHeld`: a zoom is still held.
  void saveDue(bool zoomHeld);
  // Passthrough on or off as asked, once the frame knows whether it is
  // `available` (the runtime blends, or key green stands in for it).
  void applyPassthroughToggle(bool available, Passthrough& passthrough);
  // Before the user changes what passthrough shows: passthrough that came on
  // by itself, with its key, is their choice from now on. Returns the parts
  // to store with the change.
  unsigned claimPassthrough();
  // The command, if it changes the running video's settings, Sharpen or
  // the flat screen's size; false for any other.
  bool handle(const MenuCommand& c, Passthrough& passthrough, bool pictureOpen);
  void fill(MenuView& view) const;

 private:
  VideoPlayer& player;
  Settings& settings;
  Library& library;

  // Only a room recenter separates the VR picture from the movable flat screen.
  std::optional<ScreenPlacement> otherScreen;
  bool showingSurround = false;
  std::optional<double> sharpenSaveAt;
};
