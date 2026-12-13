#pragma once

#include "image_readback.h"

#include <cstdint>

// Linear light from the picture, top row first, and the house dimmer.
struct RoomLightPush {
  float zones[2][4][4] = {};
  float house = 1;

  void boostBrightScenes();
};
static_assert(sizeof(RoomLightPush) == 132, "room.vert");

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
              double leadInRemaining);
  const RoomLightPush& light() const { return light_; }
  // First capture row with picture inside a pair of dark bars, or zero.
  // A sampling hint only: never used to place, crop or resize the video.
  uint32_t letterboxRow() const { return letterboxRow_; }

 private:
  void change(Mode mode, double now);
  void sample(const ImageReadback::Pixels& capture, float relativeAspect);

  Mode mode_ = Mode::House;
  double changed_ = 0, duration_ = 0, stepped_ = 0;
  float from_ = 1;
  RoomLightPush light_, target_;
  uint64_t sampled_ = 0;
  uint32_t letterboxRow_ = 0;
};
