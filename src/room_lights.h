// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "image_readback.h"

#include <cstdint>

// Linear light from the picture, top row first, and the house dimmer.
struct RoomLightPush {
  static constexpr float kDarkHouse = 0.008f;
  static constexpr float kPausedHouse = 0.28f;
  float zones[2][4][4] = {};
  // Two soft reflections. Their RGB fits in the spare fourth components
  // of the first three zones of each row. Shape is centre and variance
  // in normalised mount coordinates, centred at the origin.
  float shape[2][4] = {};
  float house = 1;

  // How far the house lights are up: exactly 0 while a film plays.
  float raised() const;
  void boostBrightScenes(float most = 3.5f);
  void setCircuits(bool staged);
};
static_assert(sizeof(RoomLightPush) == 164, "room.vert");

// A baked room's house lights and the light cast by its screen. Neither
// asks for a redraw: each drawn frame takes the light as it is then.
class RoomLights {
 public:
  enum class Mode { House, Playing, Paused };
  // Give the audience a moment to see the room, then let the lights
  // settle before the first picture and sound.
  static constexpr double kHold = 0.5, kFade = 1.5, kDark = 0.1;
  static constexpr double kLeadIn = kHold + kFade + kDark;

  void update(Mode mode, double now, const ImageReadback::Pixels& capture, float relativeAspect,
              double leadInRemaining, bool exact = false);
  const RoomLightPush& light() const { return light_; }
  // First capture row with picture inside a pair of dark bars, or zero.
  // A sampling hint only: never used to place, crop or resize the video.
  uint32_t letterboxRow() const { return letterboxRow_; }

 private:
  void change(Mode mode, double now);
  void sample(const ImageReadback::Pixels& capture, float relativeAspect, bool exact);
  struct Reflection {
    float energy[3] = {};
    float mass = 0, x = 0, y = 0, xx = 0, yy = 0;
    void add(const uint8_t* pixel, float area, float peak, float u, float v);
    void follow(const Reflection& target, float amount, RoomLightPush& light, int index);
  };
  Reflection reflections_[2], sources_[2];

  Mode mode_ = Mode::House;
  double changed_ = 0, duration_ = 0, stepped_ = 0;
  float from_ = 1;
  RoomLightPush light_, target_;
  uint64_t sampled_ = 0;
  uint32_t letterboxRow_ = 0;
};
