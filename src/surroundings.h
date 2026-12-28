// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "afterglow.h"
#include "afterglow_look.h"
#include "aurora.h"
#include "environment.h"
#include "eye_state.h"
#include "horizon_colour.h"
#include "image_readback.h"
#include "room_colour.h"
#include "room_lights.h"
#include "screen_light.h"
#include "steamvr_settings.h"
#include "theatre_look.h"

struct FrameScene;

// What surrounds a flat screen in the dark scene (Environment): which one is
// drawn behind it, and what SteamVR's look shows this frame (aurora.h),
// turning to its theatre look while a picture is open on the flat screen
// (TheatreLook), in the picture's colours (RoomColour); or what Afterglow
// shows (afterglow.h), its own light gone while a picture is open
// (AfterglowLook) and the picture's on the horizon instead (HorizonColour).
class Surroundings {
 public:
  struct Input {
    Environment chosen = Environment::None;  // Settings::environmentFor(picture)
    // A flat screen (or the menu alone) in the dark scene: not passthrough,
    // not a surround video, which fill the view themselves.
    bool shown = false;
    bool picture = false;  // a picture is open on it (PlaybackSession::status().open)
    bool pictureShown = false;  // ... and its first frame has arrived
    double now = 0;  // seconds
    FloorPose floor;  // FloorCentre::pose()
    // The screen's right axis (ScreenPlacement::rotation()), x and z.
    float screenRight[2] = {1, 0};
    // The latest copy of the screen's blurred picture (ScreenLight).
    ImageReadback::Pixels readback;
    // Afterglow: where the screen is from the person (its anchor's forward
    // axis, x and z), and the latest copy of its picture (PictureGlow).
    float screenAhead[2] = {0, -1};
    ImageReadback::Pixels capture;
    RoomLights::Mode lights = RoomLights::Mode::House;  // whatever is shown
    double leadInRemaining = 0;
    float relativeAspect = 1;  // visible picture aspect divided by mount aspect
    // What the person chose for SteamVR's own (SteamvrSettings); none:
    // SteamVR's defaults.
    const SteamvrEnvironment* steamvr = nullptr;
  };

  Environment shown() const { return shown_; }
  void update(const Input& in);
  // Into the frame's scene.
  void addTo(FrameScene& scene) const;
  uint32_t letterboxRow() const { return hasRoom(shown_) ? lights_.letterboxRow() : 0; }

 private:
  void colourRoom(const Input& in, const SteamvrEnvironment& look, bool light);
  void updateAfterglow(const Input& in);
  void updateSnow(double now);

  Environment shown_ = Environment::None;
  FloorPose floor_;
  // The light's state and those of the two looks with their own timing
  // follow the picture in every environment, so that changing it only
  // changes what is drawn.
  RoomLights lights_;
  AfterglowLook afterglowLook_;
  TheatreLook theatre_;
  float snow_ = 0;  // Snow Lodge's
  double snowBegan_ = 0;
  AuroraScene aurora_;
  AfterglowScene afterglow_;
  HorizonColour horizon_;
  uint64_t horizonSaw_ = 0;  // the capture HorizonColour saw last
  RoomColour room_;
  uint64_t analysed_ = 0;  // the readback RoomColour saw last
  // The screen's right axis while it last lit the floor, whether it did
  // the last frame the picture's colours were mixed in, and the quarter
  // turn the colours are placed by (0 to 3).
  float lastRight_[2] = {0, 0};
  bool lightBefore_ = false;
  int quarter_ = 0;
};
