// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_state.h"
#include "xmath.h"

#include <cstdint>

class ScreenSurface;

// Afterglow (Environment::Afterglow, shaders/afterglow.frag): a calm space
// made only of light, as just after sunset by the sea. A dark satin floor
// runs to a soft horizon under a deep sky, with the light left on the
// horizon ahead, a rose core passing through mauve into a violet dome over
// it, whose colours and place drift too slowly to see. While a picture is
// open on the flat screen the room's own light goes (AfterglowLook) and the
// picture becomes the light: the sky is black, with a few stars, over a line
// of light along the horizon behind the screen in the picture's left's and
// right's colours (HorizonColour); and the picture glows a little into the
// air around the screen and lies mirrored in the floor in front of it
// (PictureGlow, shaders/afterglow_light.vert).

// What one frame shows of it (Surroundings fills it in).
struct AfterglowScene {
  double seconds = 0;  // the drift's clock, and the glow's (PictureGlow)
  double pictureSince = 0;  // when the open picture first showed, wherever that was
  float room = 1;  // the room's own light: 1 with nothing open, 0 with a picture
  // With a picture open the light lies behind the screen: its bearing from
  // the person, x and z.
  float ahead[2] = {0, -1};
  // The picture's colours (HorizonColour), linear: the horizon's left and
  // right of the screen (0, 1), and how bright; `picture`: how much of
  // them shows, 0: the look's own, dimmed.
  float core[2][3] = {};
  float level = 0, picture = 0;
};

// shaders/afterglow.glsl, AfterglowDraw: one eye's.
struct AfterglowPush {
  float zenith[4];  // rgb: the sky overhead, linear; w: the eye's height above the floor
  float left[4];    // rgb: the core's colour left of the light's bearing; w: x of the bearing
  float across[4];  // rgb: its colour right of the bearing, less the left's; w: z of the bearing
  float dome[4];    // rgb: the dome's colour
  float pool[4];    // rgb: the floor's lift around the person; w: 1 with any
  float person[4];  // xy: the eye's x and z from where the person stands
  float shape[4];   // the core's and the dome's falloff around the horizon, 1 / their heights
  float profile[4];  // the core's long tail, line and glow; w: what the floor mirrors at grazing
  float heights[4];  // 1 / the line's and the glow's heights
};
static_assert(sizeof(AfterglowPush) == 144, "AfterglowPush must match shaders/afterglow.glsl");
// afterglow.vert's triangles: 64 columns x 80 bands of two.
constexpr uint32_t kAfterglowVertices = 64 * 80 * 6;

// shaders/afterglow_stars.vert, AfterglowStarsDraw.
struct AfterglowStarsPush {
  float light[4];  // rgb: the brightest star's light, linear
};
// Its triangles: two a star.
constexpr uint32_t kAfterglowStars = 1100;

// shaders/afterglow_light.glsl, AfterglowLightDraw.
struct AfterglowLightPush {
  float pose[3][4];  // rows of the screen's pose in local space
  float size[4];     // width, height, distance, radius of the bend (0 = flat)
  float light[4];    // x: how strong; y: the height of the floor that mirrors it
};
static_assert(sizeof(AfterglowLightPush) == 80, "AfterglowLightPush must match shaders/afterglow_light.glsl");
// afterglow_light.vert's triangles: (3 + 3) x 36 cells of two, and the
// pool's 28 x 20.
constexpr uint32_t kAfterglowLightVertices = (216 + 560) * 6;

// One eye's sky and floor: its offset from the head in room axes and height above the floor.
AfterglowPush afterglowPush(const AfterglowScene& scene, Vec3 offset, float height);
// True once the room's own light has gone: all that is left of the sky and
// floor is the horizon's light (shaders/afterglow_horizon.frag), within ...
bool afterglowHorizonOnly(const AfterglowScene& scene);
// ... this part of an eye's view, 0 to 1 across and down it (nothing if
// right <= left). tangents: of the view's left, right, down and up angles.
struct AfterglowBand {
  float left = 0, top = 0, right = 0, bottom = 0;
};
AfterglowBand afterglowHorizonBand(Quat orientation, float height, const float tangents[4]);
// The stars: `shown` false when there are none to draw.
AfterglowStarsPush afterglowStarsPush(const AfterglowScene& scene, bool& shown);
// The picture's light around `screen` at `strength` (0 to 1: PictureGlow's
// light, times the screen's opacity).
AfterglowLightPush afterglowLightPush(float floorY, const ScreenSurface& screen, float strength);
