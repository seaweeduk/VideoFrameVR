// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_state.h"
#include "frame_scene.h"
#include "room_asset.h"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <optional>
#include <vector>

// Showing the last drawn frame again instead of drawing one that would look
// the same (docs/vulkan-renderer.md, 12). A headset frame is due at every
// refresh, but the picture only changes with the video's frames: 60 fps
// video at 120 Hz changes at every other refresh. For the frames between,
// the runtime is handed the eye images it already has, with the poses they
// were drawn for, and reprojects them to where the head is now, as it does
// for every frame anyway. Nothing is acquired, recorded or submitted for them.
//
// A frame is shown again only while all of this holds, so that it cannot be
// told from a drawn one:
//  - what it shows is what the last drawn frame showed: the same picture,
//    drawn the same way, with the same picture subtitles on a flat screen,
//    and the same things over it (menus, the pointer, the controllers, text
//    subtitles, messages), each as it was drawn: its canvas not drawn on
//    since (but for the menu strip's clock and position, a second or a
//    minute on), as opaque, the same control pointed, and where it was to within
//    a pixel. So whatever is redrawn, fades, eases or moves is drawn in
//    every frame, and a menu at rest is not. Held hands are never that
//    still: the controllers and the pointer's beam may be a few pixels
//    from where they were drawn, but not where the beam meets a menu. A
//    GL seek preview, a photo still loading and the foveation view are always
//    drawn;
//  - the head has turned so little since that frame was drawn that
//    reprojection covers it (the view's edge moves by a few pixels at most),
//    and what reprojection does not follow (a flat screen and what is over
//    the picture as the eyes move, the stereo correction with its motion
//    and focus distance, a zoomed view as the head turns) moved by less
//    than a pixel;
//  - the gaze is still well inside the sharp area of that frame's density map;
//  - the frame was drawn no longer ago than kMaxAge, whatever else holds,
//    or a film's next picture is not due yet (kFilmMargin).
//
// Of SteamVR's look only where its floor is centred is compared (a recenter
// moves it). The rest is not: its floor shifts with the head, its shafts
// drift, and while a picture is open its room darkens and takes the
// picture's colours (TheatreLook, RoomColour), all of it a little at every
// refresh. Drawn for each of those steps, a film's frames were drawn more
// than twice as often as it has pictures. Each drawn frame shows the look
// as it is then, so it changes with the picture's frames, or at kMaxAge
// apart when the picture does not change, and its last step is drawn by
// kMaxAge after it. Afterglow is not compared either, for the same reasons:
// its colours drift, its room's own light goes and its horizon and light
// follow the picture (AfterglowLook, HorizonColour, PictureGlow). It needs
// no floor test: its sky, horizon and stars are at infinity and its own
// floor's pool is centred on the head, its halo and reflection lie at the
// screen's distance or beyond, which the screen's own test covers, and the
// screen's light on the floor before it is nearer but has nothing sharp in
// it, so that a shift that test allows does not show.
// A mesh has sharp detail in any direction: compare the eye's movement
// against its clearance from the room, even with no picture open.
//
// On by default on the Steam Frame, where the setting Skip repeated frames
// (Settings::frameReuse) turns it off; elsewhere off unless --frame-reuse=on
// (main.cpp).
class FrameReuse {
 public:
  // Longer ago than this, a frame is drawn again: 30 drawn frames a second
  // at least. It bounds how late a change this comparison does not see can
  // show (the picture's light on the controllers, which SceneRenderer eases
  // in the frames it draws, and SteamVR's look). Drawing less often costs
  // more than it saves on the Steam Frame: at 18 frames a second (a paused
  // video with 50 ms here) its GPU's clock falls and rises between draws
  // and one drawn frame in ten came late.
  static constexpr double kMaxAge = 0.030;
  // The same while snow falls (FrameScene::snow): at least 60 a second.
  static constexpr double kSnowAge = 0.010;
  // A frame drawn ahead has the display time predicted for it: up to this
  // much later than the frame's own.
  static constexpr double kAheadSlack = 0.001;
  // A film at 24 or 25 frames a second changes its picture every 40 to 42
  // ms, so kMaxAge alone would draw each of its pictures twice. While a
  // video's last kSteadyPictures pictures came at a steady interval of at
  // most kFilmInterval, the frames until its next picture is due (the
  // interval times kFilmMargin after the last) are shown again instead.
  // Drawn once per picture at a steady rate, no frame came late on the
  // Steam Frame, unlike the paused video drawn by age alone above. A video
  // that stops changing (paused, stalled) gets kMaxAge from the first frame
  // drawn after that. Slower videos (20 and 15 pictures a second) halve
  // their draws the same way but keep kMaxAge: their frames would be shown
  // for 56 to 75 ms, which nobody has judged in the headset.
  static constexpr double kFilmInterval = 1.0 / 23.5;
  static constexpr double kFilmMargin = 1.125;
  // At 120 Hz a 23.976 fps film sometimes takes six refreshes instead of
  // five. Over eight intervals that makes 41/960 s, above kFilmInterval,
  // and each of the next pictures gets drawn twice. Over ten, 51/1200 fits.
  static constexpr int kSteadyPictures = 10;

  // What a frame's eye images depend on.
  struct Frame {
    const FrameScene* scene = nullptr;
    uint64_t picture = 0;      // VideoPlayer::pictureVersion(), or a photo's SharedImage::content()
    uint64_t onPicture = 0;    // what FrameScene::onPicture shows (PictureSubtitles::version())
    bool alphaBlend = false;   // XrContext::setAlphaBlend
    double displayTime = 0;    // XrContext::displayTime()
    int eyeCount = 0;
    const EyeMatrices* eyes = nullptr;
    uint64_t targets = 0;      // XrContext::eyeTargetsVersion()
    // The density maps: Foveation::mapsVersion(), and per eye offset() and
    // sharpSize(). known: the maps are the app's, or there are none.
    bool mapsKnown = false;
    uint64_t maps = 0;
    VkOffset2D mapOffset[2] = {};
    VkExtent2D sharp[2] = {};
    // A canvas shown was drawn on since the last drawn frame and this
    // refresh must show it (Uploader::needsFrame()): not the strip's clock
    // or the playing position's second, which wait for a frame drawn anyway.
    bool uploads = false;
  };

  // Why a frame is drawn, or Same: the last drawn frame does as well.
  enum Reason {
    Same,
    Off,       // not enabled, or no drawn frame to show again (none yet, or one never shown again)
    Overlays,  // never shown again: a GL seek preview, a photo still loading, the foveation view
    Menu,      // what is over the picture is not what was drawn: other things, a canvas drawn
               // on, a fade, a pointed control, or one of them somewhere else
    Hands,     // the pointer or a controller moved, or a part of one (a trigger, a stick)
    Picture,   // another video frame, or other picture subtitles on it
    Scene,     // the picture is drawn another way, or onto other eye images
    Focus,     // the stereo correction moved the picture (the focus distance, the eyes' places)
    View,      // the eyes' fields of view changed
    Turn,      // the head turned too far
    Move,      // an eye moved too far for a flat screen, or for what is over the picture
    Gaze,      // the gaze moved too far from where the sharp area was drawn
    Age,       // drawn longer ago than kMaxAge
    kReasons
  };
  static const char* reasonName(Reason reason);

  void setEnabled(bool enabled) { enabled_ = enabled; }
  bool enabled() const { return enabled_; }
  // Same if showing the last drawn frame again cannot be told from drawing
  // `frame`, else the first reason found to draw it.
  Reason compare(const Frame& frame);
  // Even a slow movement can require a fresh draw for nearby objects.
  bool movingFast(const Frame& frame) const;
  // For a picture in a room (frame_loop.cpp, drawFrameAhead): how many
  // display periods to draw `frame` further along the eyes' motion, so that
  // it can be shown for longer. `previous`: the eyes tracked for the refresh
  // before. Called at every refresh, to follow them; 0 unless `drawing`.
  float roomLead(const Frame& frame, const EyeMatrices* previous, double period, bool drawing);
  // `frame` was drawn and submitted. Whether the runtime still has its eye
  // images is XrContext::canShowAgain()'s to say.
  void drawn(const Frame& frame);
  // The frame drawn last was not what its scene describes: none to show again.
  void forget() { last_.reset(); }
  // Whether the frame drawn last is too old to show again at display time
  // `t` (kMaxAge, or a film's next picture due), however little changed.
  bool tooOldAt(double t) const { return last_ && t > last_->until; }

 private:
  // What the last drawn frame showed, of what compare() looks at.
  struct Drawn {
    ClearMode clear = ClearMode::Dark;
    Environment environment = Environment::None;
    FloorPose floor;  // origin and heading of the room
    std::optional<VideoDraw> video;
    uint64_t picture = 0;
    uint64_t onPicture = 0;
    bool alphaBlend = false;
    double displayTime = 0;
    double until = 0;  // shown again up to this display time
    int eyeCount = 0;
    EyeMatrices eyes[2];
    uint64_t targets = 0;
    uint64_t maps = 0;
    VkOffset2D mapOffset[2] = {};
    // What was over the picture. A canvas's image can be replaced behind
    // its Texture: each panel's or preview's, in the overlays' order.
    std::vector<OverlayDraw> overlays;
    std::vector<VkImage> images;
    ControllerItem controllers[ControllerPass::kControllers];
    ControllerLight light;
    float pointer[4] = {};
  };
  Reason compareOverlays(const Frame& frame) const;

  bool enabled_ = false;
  RoomClearance clearance_[2];
  // roomLead(): where the eyes were a refresh ago and the step that took them
  // there, as tracked, never as drawn further along.
  Vec3 tracked_[2], step_[2];
  std::optional<Drawn> last_;  // none: no drawn frame to show again
  // The picture last drawn, and the display times the last pictures were
  // first drawn at, oldest first.
  uint64_t picture_ = 0;
  double pictureTimes_[kSteadyPictures + 1] = {};
  // Seconds between pictures, 0 if they don't change steadily.
  double pictureInterval() const;
};
