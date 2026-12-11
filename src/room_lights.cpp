#include "room_lights.h"

#include "picture_glow.h"

#include <algorithm>
#include <cmath>

void RoomLights::change(Mode mode, double now) {
  changed_ = now;
  from_ = light_.left[3];
  switch (mode) {
    case Mode::House:
      target_ = {};  // no more screen light
      sampled_ = 0;
      duration_ = 2.0;
      break;
    case Mode::Playing:
      target_.left[3] = 0.008f;
      // Four seconds from full house lights, less on resuming a film.
      duration_ = 1.0 + 3.0 * from_;
      break;
    case Mode::Paused:
      // Pausing early in the fade shouldn't turn the lights down further.
      target_.left[3] = mode_ == Mode::Playing ? std::max(from_, 0.28f) : 0.28f;
      duration_ = 1.5;
      break;
  }
  mode_ = mode;
}

// Average light, not dominant hues: a white picture lights the room and
// black gives none. As on the controllers, approximate linear by squaring.
void RoomLights::sample(const ImageReadback::Pixels& capture) {
  sampled_ = capture.serial;
  constexpr int size = PictureGlow::kRoomSize;
  constexpr int width = size / 4, height = size / 2;
  constexpr float scale = 0.18f / (width * height * 255.f * 255.f);
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 4; ++col) {
      uint32_t sum[3] = {};
      for (int y = row * height; y < (row + 1) * height; ++y) {
        const uint8_t* p = capture.pixels + y * capture.stride + col * width * 4;
        for (int x = 0; x < width; ++x, p += 4)
          for (int c = 0; c < 3; ++c) sum[c] += p[c] * p[c];
      }
      for (int c = 0; c < 3; ++c)
        target_.zones[row][col][c] = sum[capture.bgr ? 2 - c : c] * scale;
    }
  }
}

void RoomLights::update(Mode mode, double now, const ImageReadback::Pixels& capture) {
  if (mode != mode_) change(mode, now);
  if (light_.left[3] != target_.left[3]) {
    const float t = static_cast<float>(std::clamp((now - changed_) / duration_, 0.0, 1.0));
    const float f = t * t * (3 - 2 * t);
    light_.left[3] = from_ * (1 - f) + target_.left[3] * f;
  }
  if (mode == Mode::House && light_.left[3] == 1) {
    light_ = {};
    return;
  }
  if (mode != Mode::House && capture.pixels && capture.serial != sampled_) sample(capture);
  // A single 24 fps picture brings the light up about 70%. Let it fall
  // more slowly so rapid cuts don't flicker, but lose 99% in 350 ms.
  const double dt = std::clamp(now - stepped_, 0.0, 0.1);
  const float rise = static_cast<float>(-std::expm1(-dt / 0.035));
  const float fall = static_cast<float>(-std::expm1(-dt / 0.075));
  stepped_ = now;
  for (int c = 0; c < 3; ++c) {
    light_.left[c] = light_.right[c] = 0;
    for (int row = 0; row < 2; ++row)
      for (int col = 0; col < 4; ++col) {
        float& value = light_.zones[row][col][c];
        const float target = target_.zones[row][col][c];
        value += (target - value) * (target > value ? rise : fall);
        if (std::abs(target - value) < 0.00001f) value = target;
        (col < 2 ? light_.left : light_.right)[c] += value * 0.25f;
      }
  }
}
