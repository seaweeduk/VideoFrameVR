// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "surroundings.h"

#include "aurora_palettes.h"
#include "frame_scene.h"

#include <algorithm>
#include <cmath>

namespace {
// The most a bright picture brightens Snow Lodge by. 1: not at all.
constexpr float kSnowLodgeBoost = 1.6f;
}

void Surroundings::update(const Input& in) {
  shown_ = in.shown ? in.chosen : Environment::None;
  aurora_.seconds = in.now;
  floor_ = in.floor;
  if (in.room) {
    if (!lights_) lights_.emplace();
    lights_->update(*in.room, in.now, in.capture, in.relativeAspect, in.leadInRemaining,
                    shown_ == Environment::SnowLodge);
  } else {
    lights_.reset();
  }
  updateSnow(in.now);
  updateAfterglow(in);
  // SteamVR's theatre: while a picture is open in its look.
  if (shown_ != Environment::SteamVr) {
    theatre_.reset();
    lightBefore_ = false;
    return;
  }
  // As the person set SteamVR's own, unless it shows an image or Home.
  const SteamvrEnvironment look = in.steamvr ? in.steamvr->look() : SteamvrEnvironment{};
  aurora_.seconds = in.now * look.speed;
  aurora_.height = look.height;
  theatre_.update(in.picture, in.now);
  aurora_.brightness = theatre_.brightness();
  aurora_.screenLight = in.picture;
  colourRoom(in, look, in.picture);
}

// The room's colours: SteamVR's palette, its hue turning with Rainbow Speed
// (from the app's start), then the picture's, as much as the theatre look has
// come in, turned toward the screen (SteamVR's, 0x135eb8). The picture's only
// with Content-Aware Aurora Color.
void Surroundings::colourRoom(const Input& in, const SteamvrEnvironment& look, bool light) {
  AuroraPalette nominal = builtInAuroraPalette(look.palette, look.colourBrightness);
  if (look.hueSpeed > 0.0f) nominal = auroraRainbow(nominal, look.hueSpeed, in.now);
  aurora_.palette = nominal;
  if (light) {
    lastRight_[0] = in.screenRight[0];
    lastRight_[1] = in.screenRight[1];
  }
  const float w = look.contentAware ? theatre_.content() : 0.0f;
  if (w > 0.0f) {
    if (in.readback.serial != analysed_ && in.readback.pixels) {
      analysed_ = in.readback.serial;
      room_.analyse(in.readback.pixels, in.readback.stride, in.readback.bgr);
    }
    room_.step(in.now);
  }
  if (!(w > 0.0f) || !room_.valid()) return;
  // Only frames that mix count: the look's first, the picture already
  // open, picks the quarter.
  const bool lightBefore = lightBefore_;
  lightBefore_ = light;

  // Toward the screen: the colours' turn is 45° plus the screen's, whatever
  // the palette's own turn (which the fold and the blend start from).
  const Vec3 right = in.floor.directionInRoom({lastRight_[0], 0, lastRight_[1]});
  const float a = right.x, b = right.z;
  const float length = std::sqrt((a + b) * (a + b) + (a - b) * (a - b));
  const float* current = nominal.turn;
  float target[2] = {current[0], current[1]};
  if (length > 0.0f) {
    target[0] = (a + b) / length;
    target[1] = (a - b) / length;
  }
  // The nearest quarter turn from the nominal one, kept while the look
  // comes in with the screen already lighting the floor.
  if (w >= 1.0f || !lightBefore) {
    const float along = current[0] * target[0] + current[1] * target[1];
    const float across = current[0] * target[1] - current[1] * target[0];
    quarter_ = std::abs(along) > 0.70710677f ? (along > 0.0f ? 0 : 2) : (across > 0.0f ? 1 : 3);
  }
  // The target turned back by it, the colours moved round by it instead.
  float folded[2] = {target[0], target[1]};
  for (int i = 0; i < quarter_; ++i) {
    const float c = folded[0];
    folded[0] = folded[1];
    folded[1] = -c;
  }
  const float turn[2] = {current[0] + (folded[0] - current[0]) * w,
                         current[1] + (folded[1] - current[1]) * w};
  const float turnLength = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1]);
  if (turnLength > 0.0f) {
    aurora_.palette.turn[0] = turn[0] / turnLength;
    aurora_.palette.turn[1] = turn[1] / turnLength;
  }
  // The two top quarters' colours in front, at half behind.
  const float* q0 = room_.colour(0);
  const float* q1 = room_.colour(1);
  const float* sequence[4] = {q0, q1, q1, q0};
  const float scale[4] = {1.0f, 1.0f, 0.5f, 0.5f};
  for (int i = 0; i < 4; ++i) {
    const int s = (i + quarter_) & 3;
    for (int c = 0; c < 3; ++c) {
      const float p = nominal.colours[i][c];
      aurora_.palette.colours[i][c] = p + (sequence[s][c] * scale[s] - p) * w;
    }
  }
}

// Snow falls while the film isn't running. The house lights bring it in and
// take it out: full at their paused level, none at their playing one. It stops
// by itself in the end, for a headset left on.
void Surroundings::updateSnow(double now) {
  constexpr double kFalls = 600, kThins = 60;  // seconds
  const float lights = lights_ ? lights_->light().house : 0;
  snow_ = std::clamp((lights - 0.05f) / 0.2f, 0.0f, 1.0f);
  if (shown_ != Environment::SnowLodge || snow_ == 0) snowBegan_ = now;
  snow_ *= static_cast<float>(std::clamp((kFalls + kThins - (now - snowBegan_)) / kThins, 0.0, 1.0));
}

// Afterglow: its own light goes while a picture is open in it, and the
// horizon takes the picture's colours, behind the screen.
void Surroundings::updateAfterglow(const Input& in) {
  if (shown_ == Environment::Afterglow) afterglowLook_.update(in.picture, in.now);
  else afterglowLook_.reset();
  afterglow_.seconds = in.now;
  afterglow_.room = afterglowLook_.room();
  // The colours are kept until the room's own light is back.
  if (shown_ != Environment::Afterglow || (!in.picture && afterglow_.room >= 1.0f)) {
    horizon_.reset();
    horizonSaw_ = 0;  // a baked room can keep the same paused capture
  } else if (in.picture) {
    if (in.capture.serial != horizonSaw_ && in.capture.pixels) {
      horizonSaw_ = in.capture.serial;
      horizon_.analyse(in.capture);
    }
    horizon_.step(in.now);
    // A screen lying flat has no bearing: the last one stands.
    const Vec3 ahead = in.floor.directionInRoom({in.screenAhead[0], 0, in.screenAhead[1]});
    const float x = ahead.x, z = ahead.z;
    const float length = std::sqrt(x * x + z * z);
    if (length > 0.05f) {
      afterglow_.ahead[0] = x / length;
      afterglow_.ahead[1] = z / length;
    }
  }
  for (int s = 0; s < 2; ++s) std::copy(horizon_.core(s), horizon_.core(s) + 3, afterglow_.core[s]);
  afterglow_.level = horizon_.level();
  afterglow_.picture = horizon_.shown();
}

void Surroundings::addTo(FrameScene& scene) const {
  scene.environment = shown_;
  scene.floor = floor_;
  scene.aurora = aurora_;
  scene.afterglow = afterglow_;
  if (lights_) {
    scene.roomLight = lights_->light();
    if (shown_ == Environment::Cinema || shown_ == Environment::GrandCinema)
      scene.roomLight.boostBrightScenes();
    if (shown_ == Environment::SnowLodge) {
      scene.snow = snow_;
      scene.roomLight.boostBrightScenes(kSnowLodgeBoost);
    }
  }
}
