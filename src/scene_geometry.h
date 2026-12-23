// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "video_format.h"

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>

class DirectFrame;
enum class ClearMode;
struct EyeMatrices;
struct VideoDraw;

// The eye's part of every draw's push constants (shaders/common.glsl, EyeData).
struct EyeData {
  float orientation[4];  // quaternion x, y, z, w
  float position[4];     // w = the eye's index
  float tangents[4];     // left, right, down, up
  float area[4];         // render area in pixels: x, y, width, height
  float stereo[4];       // this eye's part of a stereo frame: scale xy, offset xy
  float viewer[4];       // stereo correction: eye from head centre, w = focus distance
  float camera[4];       // ... its camera from the rig centre
};
static_assert(sizeof(EyeData) == 112, "EyeData must match shaders/common.glsl");
// Where the draw's block starts in the push constants, and their size.
constexpr uint32_t kDrawPushOffset = sizeof(EyeData);
constexpr uint32_t kPushConstantBytes = 256;

// Draw flags (shaders/video.glsl).
enum VideoFlag : uint32_t {
  kFlip = 1,
  kBaseLevel = 2,
  kLook = 4,
  kKeyGreen = 8,
  kAlphaOut = 16,
  kPackedAlpha = 32,
  kChromaKey = 64,
  kCorrect = 128,
  kYuv = 512,
  kTvGamma = 1024,
  kPhoto = 2048,
  kColourKey = 4096,
  kHlg = 8192,  // HDR: HLG signals, not PQ (video.glsl)
};

// shaders/surround.glsl, SurroundDraw.
struct SurroundPush {
  // xyz: columns of the rotation from local space into the picture's axes;
  // w: VideoDraw::balance
  float toPicture[3][4];
  float params[4];        // x fisheye field of view (radians), y zoom; zw Kr, Kb (kYuv)
  float adjust[4];  // w: sharpening strength
  float chroma[4];
  float alpha[4];    // zw: kYuv, the chroma lookup's offset
  uint32_t mode[4];  // x projection, y flags, z footprint taps (antiShimmerTaps), w opacity percent
  float yuv[4];      // kYuv: YuvColor::range, neutralRange while a mask or key is read
};
static_assert(sizeof(SurroundPush) == 144 && offsetof(SurroundPush, mode) == 112,
              "SurroundPush must match shaders/surround.glsl");
static_assert(kDrawPushOffset + sizeof(SurroundPush) <= kPushConstantBytes, "push constants");

// shaders/screen.glsl, ScreenDraw.
struct ScreenPush {
  float pose[3][4];  // rows of the screen's pose
  float size[4];     // width, height, distance, radius
  float color[4];    // rgb: without a picture its colour, with one VideoDraw::balance; a: opacity
  float adjust[4];  // w: sharpening strength
  uint32_t mode[4];  // x letterbox row, y flags, z footprint taps, w capture height
  float yuv[4];      // kYuv: YuvColor
  float yuvMatrix[4];
};
static_assert(sizeof(ScreenPush) == 144 && offsetof(ScreenPush, mode) == 96,
              "ScreenPush must match shaders/screen.glsl");
static_assert(kDrawPushOffset + sizeof(ScreenPush) <= kPushConstantBytes, "push constants");

// mpv's image: BT.709's Kr and Kb.
constexpr float kImageKr = 0.2126f, kImageKb = 0.0722f;

// An eye's push-constant data for this frame (the whole frame as its part).
EyeData eyeData(const EyeMatrices& eye, const VkRect2D& area, int index);
// This eye's part of a stereo frame (left: left or top half), as EyeData::stereo.
void stereoRect(StereoLayout stereo, int eye, float* rect);
// surround.frag's projection number for a surround format, and a fisheye's
// field of view. eyeAspect: one eye's picture, width / height.
int surroundProjection(const VideoFormat& format, float eyeAspect, float& fisheyeFov);

// Video v's turn as the surround shader takes it: local space into the
// picture's axes, the transpose of its rotation (columns).
void toPicture(const VideoDraw& v, float (*columns)[4]);

// The stereo correction for eye `index` into eye, if on.
bool correctEye(const VideoDraw& v, int index, EyeData& eye);

// The flat screen's push constants. flags: drawVideo()'s.
ScreenPush screenPush(const VideoDraw& v, ClearMode clear, float sharpen, uint32_t flags,
                      const DirectFrame* yuv);

// A surround draw's push constants for eye `index`, its correction (if on)
// into eye. flags: drawVideo()'s; with this draw's added, in mode.y.
SurroundPush surroundPush(EyeData& eye, int index, const VideoDraw& v, ClearMode clear,
                          float sharpen, uint32_t flags, const DirectFrame* yuv);

// A rectangle of the eye's pixels (in `area`) that the opaque flat screen
// covers wholly, as screen.vert draws it: the two columns of a flat screen
// or all 65 of a curved one projected, kept kMargin pixels
// inside them (rounding, and a density map's coarse
// fragments, whose one sample decides all their pixels), rounded inward.
// Empty where that can't be shown: the screen near or behind the eye, folded
// over itself, or too little of it in view to be worth more draws.
VkRect2D insideScreen(const VideoDraw& v, const EyeMatrices& eye, const VkRect2D& area);
