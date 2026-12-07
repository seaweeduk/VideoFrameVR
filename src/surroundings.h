#pragma once

#include "aurora.h"
#include "environment.h"
#include "eye_state.h"
#include "room_colour.h"
#include "screen_light.h"
#include "steamvr_settings.h"
#include "theatre_look.h"

struct FrameScene;

// What surrounds a flat screen in the dark scene (Environment): which one is
// drawn behind it, and what SteamVR's look shows this frame (aurora.h),
// turning to its theatre look while a picture is open on the flat screen
// (TheatreLook), in the picture's colours (RoomColour).
class Surroundings {
 public:
  struct Input {
    Environment chosen = Environment::None;  // Settings::environment
    // A flat screen (or the menu alone) in the dark scene: not passthrough,
    // not a surround video, which fill the view themselves.
    bool shown = false;
    bool picture = false;  // a picture is open on it (PlaybackSession::status().open)
    double now = 0;  // seconds
    FloorPose floor;  // FloorCentre::pose()
    // The screen's right axis (ScreenPlacement::rotation()), x and z.
    float screenRight[2] = {1, 0};
    // The latest copy of the screen's blurred picture (ScreenLight).
    ScreenLight::Readback readback;
    // What the person chose for SteamVR's own (SteamvrSettings); none:
    // SteamVR's defaults.
    const SteamvrEnvironment* steamvr = nullptr;
  };

  void update(const Input& in);
  // Into the frame's scene.
  void addTo(FrameScene& scene) const;

 private:
  void colourRoom(const Input& in, const SteamvrEnvironment& look, bool light);

  Environment shown_ = Environment::None;
  FloorPose floor_;
  AuroraScene aurora_;
  TheatreLook theatre_;
  RoomColour room_;
  uint64_t analysed_ = 0;  // the readback RoomColour saw last
  // The screen's right axis while it last lit the floor, whether it did
  // the last frame the picture's colours were mixed in, and the quarter
  // turn the colours are placed by (0 to 3).
  float lastRight_[2] = {0, 0};
  bool lightBefore_ = false;
  int quarter_ = 0;
};
