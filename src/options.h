// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "anti_shimmer.h"
#include "foveation.h"

#include <optional>
#include <string>
#include <vector>

// --open-menu: the menu page opened at start.
enum class StartMenu { None, Strip, Browser, Settings, Seek };

struct Options {
  std::string file;
  // Empty selects defaults for the OpenXR GPU, after device creation.
  std::string hwdec;
  std::string previewHwdec;
  bool mirror = true;
  bool timing = false;
  float refreshRate = -1;  // --refresh-rate, never saved; -1 makes no request
  bool xrTest = false;
  bool fixedView = false;
  StartMenu startMenu = StartMenu::None;
  // Foveation for this run (--foveation, --foveation-gaze); never saved.
  bool foveationSet = false;
  FoveationLevel foveation = FoveationLevel::High;
  FoveationGaze foveationGaze;
  bool runtimeDensityMaps = false;  // --sharp-area=runtime
  // --resolution for this run, never saved: eye pixels across, or a percent
  // of 1× (eye_resolution.h); 0 = the setting's.
  int resolutionPixels = 0;
  double resolutionPercent = 0;
  // --resolution-cycle: eye pixels across, taken in turn every so many
  // seconds for this run (scripted switches, A/B comparison by eye).
  std::vector<int> resolutionCycle;
  double resolutionCycleSeconds = 10;
  // --video-pipeline: -1 = on with V4L2 decoding (the Frame), else 0/1.
  int videoPipeline = -1;
  bool decoderQueue = true;  // Frame V4L2 only; --decoder-queue=off for comparison
  // --frame-reuse at start, never saved: -1 = the setting's on the Steam
  // Frame, off elsewhere, else 0/1.
  int frameReuse = -1;
  // --anti-shimmer for this run, never saved.
  bool antiShimmerSet = false;
  AntiShimmer antiShimmer = AntiShimmer::On;
  bool showPerformance = false;  // --show-performance for this run, never saved
  bool showFoveation = false;  // --show-foveation, never saved
  float menuLodBias = 0.0f;    // --menu-sharpness
  int sharpBins = 0, ring = -1;  // run-only overrides
  bool firstRun = false;  // --first-run: setup whatever the profile has
  bool stashSync = false;  // --stash-sync
  std::string control;  // --control: the control socket's path; empty = none
};

// What the desktop and Frame video paths differ by outside the player,
// decided once from the options. The Frame's launcher asks for its V4L2
// decoder (--hwdec=v4l2m2m), which leaves frames in its own buffers; each
// fact is what one place does about that.
struct PlatformPolicy {
  bool directVideo = false;        // the eyes sample decoded frames
  bool egl = false;                // GL through EGL, whatever the GPU
  bool pipelineByDefault = false;  // --video-pipeline's default
  bool earlyRender = false;        // mpv renders before xrWaitFrame
  bool followVisibility = false;   // the player and stick seek follow session visibility
  bool eyeDeadlines = false;       // hint when a film's eye images need to finish
};
PlatformPolicy platformPolicy(const Options& opts);

// The command line into opts. Returns the exit code when the program ends
// here (usage, --version, --save-diagnostics, a bad option), else nothing.
std::optional<int> parseOptions(int argc, char** argv, Options& opts);
