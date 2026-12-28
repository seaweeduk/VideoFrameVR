// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Treehouse. Every surface has two pictures in the atlas: how it looks with
// the house lights up, and how a white film lights it.
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 capture;  // from metres on the screen plane to the captured picture
  vec4 picture;  // half extent (m), centre height, how far the house lights are up
  vec4 screen;   // house dimmer, centre of mount
  vec4 eye;      // xyz in the room, daylight above the paused level
} pc;

layout(constant_id = 0) const int kSurface = 0;
layout(constant_id = 1) const int kLighting = 0;
// At pause the film still lights the room and shows in the boards, but the
// lamps take over.
const float kSpill = 0.73;
const float kMirror = 0.25;
const bool kDark = kLighting == 1;
const bool kLit = kLighting == 2;
const bool kDeck = kSurface == 1;
const bool kEdges = kSurface == 2;
const bool kSky = kSurface == 3;
