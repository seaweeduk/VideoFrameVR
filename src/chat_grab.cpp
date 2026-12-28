// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_grab.h"

#include "controls.h"
#include "vr_input.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kDegrees = kPi / 180;

// What counts as pointing at it (this far beside it) and as touching it.
constexpr float kBeside = 3 * kDegrees;
constexpr float kTouch = 0.08f;  // metres
// The hand moves or turns this far before the tablet comes along.
constexpr float kMove = 0.03f;  // metres
constexpr float kTurn = 8 * kDegrees;
constexpr float kStickUsed = 0.5f;
// It turns to the viewer in this time, from wherever it faced.
constexpr double kFaceSeconds = 0.25;
constexpr float kUpright = 45 * kDegrees;  // a head leaning over farther is lying down

// The stick: a second takes it this many times as large, or as far.
constexpr float kSizeRate = 2.0f, kDistanceRate = 2.5f;
// Its width for each metre it is away, and how far it goes (metres).
constexpr float kNarrowest = 0.25f, kWidest = 1.0f;
constexpr float kNearest = 0.3f, kFarthest = 6.0f;

bool stickUsed(const HandState& hand) {
  return std::max(std::abs(hand.stickX), std::abs(hand.stickY)) > kStickUsed;
}

// A stick's push toward an end of the range; a value already past it stays.
float pushed(float value, bool more, float rate, float dt, float least, float most) {
  const float next = value * std::pow(rate, more ? dt : -dt);
  return more ? std::max(value, std::min(next, most)) : std::min(value, std::max(next, least));
}

Vec3 mix(Vec3 from, Vec3 to, float part) { return from + (to - from) * part; }

}  // namespace

bool ChatGrab::reaches(const HandState& hand, const ChatPlace& place) {
  const Mat4 toTablet = transposedRotation(place.pose);
  const Vec3 at = transformDir(toTablet, hand.aimPosition - transformPoint(place.pose, {}));
  const Vec3 dir = transformDir(toTablet, hand.pointDir);
  const auto beside = [&](Vec3 p) {
    return std::hypot(std::max(std::abs(p.x) - place.width / 2, 0.0f),
                      std::max(std::abs(p.y) - place.height() / 2, 0.0f));
  };
  if (std::hypot(beside(at), at.z) < kTouch) return true;
  if (at.z * dir.z >= 0) return false;  // it points away
  const float distance = -at.z / dir.z;
  return beside(at + dir * distance) < distance * std::tan(kBeside);
}

bool ChatGrab::moved(const Pressed& from, const HandState& hand) {
  const Quat turn = hand.aimOrientation * conjugate(from.orientation);
  return length(hand.aimPosition - from.position) > kMove ||
         2 * std::acos(std::min(std::abs(turn.w), 1.0f)) > kTurn;
}

void ChatGrab::update(const ControllerState& input, const ControllerState& raw, const Frame& frame,
                      ControlInput& controls, ChatPlace& place) {
  for (int h = 0; h < 2; ++h) {
    const HandState& hand = input.hands[h];
    if (hand.gripPressed && hand.poseValid && frame.visible && !frame.onMenu[h] && reaches(hand, place))
      pressed_ = Pressed{h, hand.aimPosition, hand.aimOrientation};
  }
  if (pressed_) {
    const int h = pressed_->hand;
    const HandState& hand = input.hands[h];
    // Either hand's stick goes with a grip.
    if (!hand.grip || (hand.controls & ~controlBit(Control::Grip)) || stickUsed(input.hands[0]) ||
        stickUsed(input.hands[1])) {
      pressed_.reset();
    } else if (hand.poseValid && moved(*pressed_, hand)) {
      const Vec3 headUp = transformDir(rotation(frame.headRotation), {0, 1, 0});
      held_ = Held{h,
                   transformPoint(poseInverse(hand.aimPosition, hand.aimOrientation),
                                  transformPoint(place.pose, {})),
                   transformDir(place.pose, {0, 0, 1}),
                   transformDir(place.pose, {0, 1, 0}),
                   frame.now,
                   headUp.y < std::cos(kUpright)};
      pressed_.reset();
      controls.take(h);
    }
  }
  if (held_ && !raw.hands[held_->hand].grip) held_.reset();
  if (held_ && raw.hands[held_->hand].poseValid && frame.headValid)
    follow(raw.hands[held_->hand], frame, place);
}

void ChatGrab::follow(const HandState& hand, const Frame& frame, ChatPlace& place) {
  Vec3 middle = transformPoint(poseMatrix(hand.aimPosition, hand.aimOrientation), held_->middle);
  const float distance = length(middle - frame.head);
  const StickDirections stick = stickDirections(hand);
  if (stick.up || stick.down)
    place.width = pushed(place.width, stick.up, kSizeRate, frame.dt, kNarrowest * distance, kWidest * distance);
  if (stick.right || stick.left) {
    const float by = pushed(distance, stick.right, kDistanceRate, frame.dt, kNearest, kFarthest) / distance;
    middle = mix(frame.head, middle, by);
    place.width *= by;
    held_->middle = transformPoint(poseInverse(hand.aimPosition, hand.aimOrientation), middle);
  }
  const Vec3 up = held_->lying ? transformDir(rotation(frame.headRotation), {0, 1, 0}) : Vec3{0, 1, 0};
  const float part = static_cast<float>(std::min((frame.now - held_->since) / kFaceSeconds, 1.0));
  const float eased = part * part * (3 - 2 * part);
  // Straight above or below the viewer it stays turned as it is.
  facingBasis(normalize(mix(held_->back, normalize(frame.head - middle), eased)), mix(held_->up, up, eased),
              place.pose);
  place.pose.m[12] = middle.x, place.pose.m[13] = middle.y, place.pose.m[14] = middle.z;
}
