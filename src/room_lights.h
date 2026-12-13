#pragma once

#include "image_readback.h"

#include <cstdint>

// The two halves for distant surfaces and a 4 by 2 grid for those near
// the picture, top row first. left.w scales the dimmable part of the bake.
struct RoomLightPush {
  float left[4] = {0, 0, 0, 1};
  float right[4] = {};
  float zones[2][4][4] = {};
};
static_assert(sizeof(RoomLightPush) == 160, "room.vert");

// A baked room's house lights and the light cast by its screen. Neither
// asks for a redraw: each drawn frame takes the light as it is then.
class RoomLights {
 public:
  enum class Mode { House, Playing, Paused };

  void update(Mode mode, double now, const ImageReadback::Pixels& capture);
  const RoomLightPush& light() const { return light_; }

 private:
  void change(Mode mode, double now);
  void sample(const ImageReadback::Pixels& capture);

  Mode mode_ = Mode::House;
  double changed_ = 0, duration_ = 0, stepped_ = 0;
  float from_ = 1;
  RoomLightPush light_, target_;
  uint64_t sampled_ = 0;
};
