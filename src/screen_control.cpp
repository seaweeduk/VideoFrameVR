#include "screen_control.h"

#include "vr_input.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>

namespace {

// Screen distance and height increments:
// meters a second for each stick pushed up (down: back), however far.
constexpr float kDistanceRate = 0.5f;
constexpr float kHeightRate = 0.5f;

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
  {
    const ScreenSurface surface(screen, frame.aspect);
    for (int i = 0; i < 2; ++i) {
      const HandState& h = input.hands[i];
      Pointing& p = pointing_[i];
      p = {};
      if (!h.poseValid || frame.onMenu[i]) continue;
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
    if (resizing)
      resize(*resizing, input.hands[hold_->hand], frame.aspect, screen);
    else
      carry(std::get<Carrying>(hold_->how), input.hands[hold_->hand], frame.up, screen);
  }

  // A corner held takes the stick's job of sizing the screen.
  if (frame.sticksFree && !frame.menuHeld && !resizing) {
    const float push = verticalPushes(input) * frame.dt;
    const int grips = input.hands[0].grip + input.hands[1].grip;
    if (push != 0 && grips < 2) {
      if (grips == 0)
        screen.size.distance += push * kDistanceRate;
      else
        screen.size.height += push * kHeightRate;
      screen.size = screen.size.clamped();
      shown_ = grips == 0 ? GestureValue::ScreenDistance : GestureValue::ScreenHeight;
      shownAt_ = frame.now;
    }
  }

  ScreenCorner corner = resizing ? resizing->corner : ScreenCorner{};
  for (const Pointing& p : pointing_)
    if (!corner.valid()) corner = p.corner;
  handle_ = cornerHandle(ScreenSurface(screen, frame.aspect), corner);
  return screen.size != before;
}

void ScreenControl::reset() {
  hold_.reset();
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
    hold_ = Hold{hand, Carrying{poseInverse(h.aimPosition, h.aimOrientation),
                                transformPoint(screen.pose(), {0.0f, 0.0f, -screen.size.distance})}};
  }
}

void ScreenControl::carry(const Carrying& carrying, const HandState& h, Vec3 up,
                          ScreenPlacement& screen) {
  // The centre moves with the hand; the screen turns about the viewer to face it.
  const Vec3 centre =
      transformPoint(poseMatrix(h.aimPosition, h.aimOrientation) * carrying.startInverse,
                     carrying.startCentre);
  const Vec3 offset = centre - screen.anchorPosition;
  const float distance = length(offset);
  Mat4 basis;
  if (distance > ScreenSize::kMinDistance &&
      facingBasis(offset * (-1.0f / distance), up, basis)) {
    screen.anchorRotation = basis;
    screen.turn = 0.0f;
    screen.size.distance = distance;
    screen.size = screen.size.clamped();
  }
}

void ScreenControl::resize(const Resizing& resizing, const HandState& h, float aspect,
                           ScreenPlacement& screen) {
  // The place pointed at along the line from the centre through the corner,
  // as a part of where it was taken: the screen grows by as much.
  float x, y;
  if (!ScreenSurface(screen, aspect).hit(h.aimPosition, h.pointDir, x, y)) return;
  const float taken =
      resizing.start.x * resizing.startCornerX + resizing.start.y * resizing.startCornerY;
  if (taken <= 1e-6f) return;
  const float now = x * resizing.startCornerX + y * resizing.startCornerY;
  screen.size.height = resizing.startHeight * now / taken;
  screen.size = screen.size.clamped();
}
