// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "screen_control.h"

#include "hold_boost.h"
#include "vr_input.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>

namespace {

// Screen distance and height increments: meters a second for each stick
// pushed up (down: back), however far, up to kProportionalFrom meters;
// past it the same share of the value a second, which looks as even. Kept
// pushed, up to kBoost.most times as fast.
constexpr float kDistanceRate = 0.5f;
constexpr float kHeightRate = 0.5f;
constexpr float kProportionalFrom = 3.0f;
constexpr HoldBoost kBoost{0.5, 0.5, 4};

// Sticks pushed up less those pushed down, adding both hands' bindings.
int verticalPushes(const ControllerState& input) {
  int pushes = 0;
  for (const HandState& h : input.hands) {
    const StickDirections d = stickDirections(h);
    pushes += d.up - d.down;
  }
  return pushes;
}

}  // namespace

bool ScreenControl::update(const ControllerState& input, const Frame& frame,
                           ScreenPlacement& screen) {
  const ScreenSize before = screen.size;
  if (hold_ && !input.hands[hold_->hand].select) hold_.reset();
  // The menu closed lets go of a corner. Taking a hold needs a fresh press,
  // so the trigger still held doesn't carry the screen instead.
  if (hold_ && !frame.menuOpen && std::holds_alternative<Resizing>(hold_->how)) hold_.reset();
  {
    const ScreenSurface surface = shownSurface(screen, frame.shown);
    for (int i = 0; i < 2; ++i) {
      const HandState& h = input.hands[i];
      Pointing& p = pointing_[i];
      p = {};
      if (!frame.menuOpen || !h.poseValid || frame.onMenu[i]) continue;
      p.onScreen = surface.hit(h.aimPosition, h.pointDir, p.x, p.y);
      if (p.onScreen) p.corner = cornerAt(surface, p.x, p.y);
    }
    for (int i = 0; i < 2 && !hold_ && !frame.menuHeld; ++i) {
      const HandState& h = input.hands[i];
      if (h.selectPressed && h.poseValid && !frame.onMenu[i] && !h.grip && !frame.triggerTaken[i])
        takeHold(i, h, surface, screen);
    }
  }

  const Resizing* resizing = hold_ ? std::get_if<Resizing>(&hold_->how) : nullptr;
  if (hold_ && input.hands[hold_->hand].poseValid) {
    if (resizing) {
      resize(*resizing, input.hands[hold_->hand], frame.shown, screen);
      showSize(frame.now);
    } else {
      carry(std::get<Carrying>(hold_->how), input.hands[hold_->hand], frame.headUp, screen);
    }
  }

  // A corner held takes the stick's job of sizing the screen.
  const int pushes = frame.sticksFree && !frame.menuHeld && !resizing ? verticalPushes(input) : 0;
  const int grips = input.hands[0].grip + input.hands[1].grip;
  if (pushes != 0 && grips < 2) {
    const StickPush push{pushes > 0 ? 1 : -1,
                         grips == 0 ? GestureValue::ScreenDistance : GestureValue::ScreenHeight,
                         frame.now};
    if (!push_ || push_->direction != push.direction || push_->value != push.value) push_ = push;
    const float boost = static_cast<float>(kBoost.factor(frame.now - push_->since));
    float& value = grips == 0 ? screen.size.distance : screen.size.height;
    const float rate = (grips == 0 ? kDistanceRate : kHeightRate) *
                       std::max(1.0f, value / kProportionalFrom) * boost;
    value += pushes * frame.dt * rate;
    screen.size = screen.size.clamped();
    // The held point goes along, so that the pointer keeps its place on it.
    if (grips == 0 && hold_) hold_->how = carryingFrom(input.hands[hold_->hand], screen);
    shown_ = push.value;
    shownAt_ = frame.now;
  } else {
    push_.reset();
  }

  ScreenCorner corner = resizing ? resizing->corner : ScreenCorner{};
  for (const Pointing& p : pointing_)
    if (!corner.valid()) corner = p.corner;
  handle_ = cornerHandle(shownSurface(screen, frame.shown), corner);
  return screen.size != before;
}

void ScreenControl::reset() {
  hold_.reset();
  push_.reset();
  pointing_[0] = pointing_[1] = {};
  handle_.clear();
  shownAt_ = -1e9;
}

void ScreenControl::takeHold(int hand, const HandState& h, const ScreenSurface& surface,
                             const ScreenPlacement& screen) {
  const Pointing& p = pointing_[hand];
  if (p.corner.valid()) {
    hold_ = Hold{hand, Resizing{p.corner, p, p.corner.sx * surface.width() / 2,
                                p.corner.sy * surface.height() / 2, screen.size.height}};
  } else {
    hold_ = Hold{hand, carryingFrom(h, screen)};
  }
}

ScreenControl::Carrying ScreenControl::carryingFrom(const HandState& h, const ScreenPlacement& screen) {
  return {poseInverse(h.aimPosition, h.aimOrientation),
          transformPoint(screen.pose(), {0.0f, 0.0f, -screen.size.distance})};
}

void ScreenControl::carry(const Carrying& carrying, const HandState& h, Vec3 headUp,
                          ScreenPlacement& screen) {
  // The held point moves with the hand. The screen turns about the viewer, as
  // far away and raised as much as it is, until its centre is in that
  // direction.
  const Vec3 offset =
      transformPoint(poseMatrix(h.aimPosition, h.aimOrientation) * carrying.startInverse,
                     carrying.startCentre) -
      screen.anchorPosition;
  const float reach = length(offset), distance = screen.size.distance,
              elevation = screen.size.elevation;
  const float along = std::hypot(distance, elevation);
  Mat4 facing;
  if (reach > 1e-3f && facingBasis(offset * (-1.0f / reach), uprightFor(offset, headUp), facing)) {
    // Tipped back about its x axis by the elevation's angle, so that
    // (0, elevation, -distance) in it is along the offset.
    Mat4 tip;
    tip.m[5] = tip.m[10] = distance / along;
    tip.m[9] = elevation / along;
    tip.m[6] = -tip.m[9];
    screen.anchorRotation = facing * tip;
    screen.turn = 0.0f;
  }
}

void ScreenControl::resize(const Resizing& resizing, const HandState& h, const ShownPart& shown,
                           ScreenPlacement& screen) {
  // The place pointed at along the line from the centre through the corner,
  // as a part of where it was taken: the screen grows by as much.
  float x, y;
  if (!shownSurface(screen, shown).hit(h.aimPosition, h.pointDir, x, y)) return;
  const float taken =
      resizing.start.x * resizing.startCornerX + resizing.start.y * resizing.startCornerY;
  if (taken <= 1e-6f) return;
  const float now = x * resizing.startCornerX + y * resizing.startCornerY;
  screen.size.height = resizing.startHeight * now / taken;
  screen.size = screen.size.clamped();
}
