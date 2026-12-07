#pragma once

#include "aurora.h"
#include "environment.h"
#include "eye_state.h"

struct FrameScene;

// What surrounds a flat screen in the dark scene (Environment): which one is
// drawn behind it, and what SteamVR's look shows this frame (aurora.h).
class Surroundings {
 public:
  struct Input {
    Environment chosen = Environment::None;  // Settings::environment
    // A flat screen (or the menu alone) in the dark scene: not passthrough,
    // not a surround video, which fill the view themselves.
    bool shown = false;
    double now = 0;  // seconds
    FloorPose floor;  // FloorCentre::pose()
  };

  void update(const Input& in);
  // Into the frame's scene.
  void addTo(FrameScene& scene) const;

 private:
  Environment shown_ = Environment::None;
  FloorPose floor_;
  AuroraScene aurora_;
};
