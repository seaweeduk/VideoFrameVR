// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "afterglow.h"
#include "anti_shimmer.h"
#include "aurora.h"
#include "controller_pass.h"
#include "curved_panel.h"
#include "environment.h"
#include "eye_state.h"
#include "flat_screen.h"
#include "foveation.h"
#include "panel_hover.h"
#include "room_lights.h"
#include "stereo_correction.h"
#include "video_format.h"
#include "video_memory.h"
#include "xmath.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <variant>
#include <vector>

struct Texture;

// What the eye images are cleared to, and how passthrough is drawn.
enum class ClearMode {
  Dark,         // the empty scene
  KeyGreen,     // the room shows where a streamer keys green out (a PC set to it: Settings::keyGreen)
  Transparent,  // native passthrough: alpha blended over the camera (premultiplied)
};

// The video, a photo or the empty flat screen.
struct VideoDraw {
  const Texture* texture = nullptr;  // none yet: nothing is drawn in its place
  VideoFormat format;
  float frameAspect = 16.0f / 9.0f;  // the whole frame's width / height (both eyes, if stereo)
  ShownPart shown;                   // what of it the flat screen shows
  bool flip = false;
  ScreenPlacement screen;
  // Brightness, contrast, saturation -1..1: photos, and videos while
  // readsFrame(); else mpv or the decoded frame's YuvColor adjusts video.
  float adjust[3] = {0, 0, 0};
  bool tvGamma = false;  // mpv's image: VideoPlayer::tvGammaImage()
  bool photo = false;
  // The colour balance (ColourBalance::gains): red, green and blue gains on
  // the picture's light, minus 1 (0 = unchanged).
  float balance[3] = {0, 0, 0};
  int opacity = 100;  // percent, blended over the room (ClearMode::Transparent)
  bool mipmaps = true;          // trilinear through the mipmaps, else the full-size level
  AntiShimmer antiShimmer = AntiShimmer::Off;  // ... sampled over each pixel's footprint
  bool look = false;            // tone curve and vignette
  float sharpen = 0;            // sharpening strength (Settings::sharpen / 100), 0 = off
  SeeThrough seeThrough;        // with passthrough on: the packed mask or a keyed green screen
  KeySliders key;               // ... its key's softness, spill and shrink
  StereoCorrection correction;
  uint32_t letterboxRow = 0;  // RoomLights' hint for filtering the edges inside a video

  // A packed mask or a key is read from the frame (the surround, with
  // passthrough shown), or the key's colour is picked from it: it reads the frame as it came, and the picture
  // settings are applied to what is shown.
  bool readsFrame(ClearMode clear) const {
    return clear != ClearMode::Dark && format.projection != Projection::Flat &&
           (seeThrough.packedAlpha || seeThrough.greenKey > 0 || seeThrough.colourKey ||
            seeThrough.picking);
  }
};

// A canvas on a flat quad (text, markers) or on part of a cylinder (menus).
struct PanelItem {
  const Texture* texture = nullptr;  // premultiplied alpha
  Mat4 model;                        // flat: the unit quad (-0.5..0.5) into local space
  std::optional<CurvedPanel> curved;  // instead of model
  std::optional<PanelHover> hover;
  float opacity = 1;  // faded out toward 0
  float uv[4] = {0, 1, 0, 1};  // flat: the part of the texture shown, u0, u1, v0, v1
  bool withNextFrame = false;  // what changes in it shows with the next frame drawn anyway
};
// Laser-coloured quads: corner handles, chat's outline.
struct QuadsItem {
  std::vector<Quad> quads;
  float opacity = 1;  // faded out toward 0
};
// A seat marker anchored in the room, behind the panels.
struct SeatMarker {
  Quad corners;
  enum class Style { Ring, Star, GoldRing } style;
};
// The pointer's beam, facing each eye, and optional dot at the target.
struct LaserItem {
  Vec3 from, to, dot;
  float dotRadius = 0;  // per meter from the eye, so it looks the same size at any distance
  float opacity = 1;  // faded out toward 0
};
// The seek preview's frame (seek_preview.h): one eye's picture of a flat
// video; of a surround one the middle 16:9 of its front 180° as a 180°
// video stores it (fisheye unwarped, 360° cut to the front). Bent around a
// cylinder, it is the unit quad's x that runs round it.
struct PreviewItem {
  const Texture* texture = nullptr;  // the whole frame, both eyes if stereo
  Mat4 model;                        // the unit quad (-0.5..0.5) into local space
  // Curved: around the model's Y axis, -Z the middle, between -halfAngle and
  // +halfAngle (radians) at this radius (the model then scales only y).
  float radius = 0, halfAngle = 0;
  VideoFormat format;
  bool stereo = true;  // each eye its own picture of a 3D video, else both the left
  bool flip = false;
  float opacity = 1;  // faded out toward 0
};
// One current of light in setup space, packed for constellation.vert.
struct Constellation {
  float model[3][4];  // rows, relative to the eye point at placement
  float flight[4][4];  // cubic Bezier from behind the shoulder to the circle
  float iconX, iconY, iconSize, radius;  // arc length and height of the centre, metres
  float seconds, opacity, side, axisBehind;
};
using OverlayDraw = std::variant<PanelItem, QuadsItem, SeatMarker, LaserItem, PreviewItem, Constellation>;

struct RoomSeat;

// Everything one frame draws, built by main.cpp, recorded by SceneRenderer.
struct FrameScene {
  ClearMode clear = ClearMode::Dark;
  Environment environment = Environment::None;  // room-fixed, behind a flat screen
  FloorPose floor;  // origin and heading shared by the background draws
  const RoomSeat* seat = nullptr;
  RoomLightPush roomLight;  // baked rooms only
  bool returningToHouse = false;  // the film has ended, but its light can linger
  float snow = 0;  // how much of Snow Lodge's snowfall shows
  bool smoothRoom = false;  // Settings::smoothRooms
  AuroraScene aurora;  // Environment::SteamVr's
  AfterglowScene afterglow;  // Environment::Afterglow's
  std::optional<VideoDraw> video;
  // Over the video and part of its picture, fixed to the flat screen
  // (picture subtitles): FrameReuse compares their version with the picture's.
  // Drawn only with a video picture.
  std::vector<OverlayDraw> onPicture;
  std::vector<OverlayDraw> overlays;  // over the video, in drawing order
  // The controllers in the user's hands, over everything else (they are
  // nearer than any of it), in controllerLight.
  ControllerItem controllers[ControllerPass::kControllers];
  bool controllersDrawn() const {
    return std::any_of(std::begin(controllers), std::end(controllers),
                       [](const ControllerItem& c) { return c.opacity > 0; });
  }
  ControllerLight controllerLight;
  // Beam, dot and screen handles: pointerLinear fills RGB, alpha stays opaque.
  float pointer[4] = {0, 0, 0, 1};
  bool showFoveation = false;
  FoveationDebug foveation[2];
};
