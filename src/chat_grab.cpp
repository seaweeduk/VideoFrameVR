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
// The hand moves or turns this far before the tablet comes along. One that
// didn't for so long rests.
constexpr float kMove = 0.03f;  // metres
constexpr float kTurn = 8 * kDegrees;
constexpr double kRestSeconds = 1.5;
constexpr double kPassSeconds = 0.2;  // on the tablet for less, it only passes
constexpr float kStickUsed = 0.5f;
// Picked up, it catches up with what the hand moved before that; let go, it
// turns to the viewer, but only from farther than this. Text is then
// less than half as wide.
constexpr double kCatchUpSeconds = 0.12, kSettleSeconds = 0.3;
constexpr float kUnreadable = 65 * kDegrees;
constexpr float kUpright = 45 * kDegrees;  // a head leaning over farther is lying down

// The stick: a second takes it this many times as large, or as far.
constexpr float kSizeRate = 2.0f, kDistanceRate = 2.5f;
// A button that sizes it: a press this many times as large, and held this
// long (seconds) it goes on at the stick's rate.
constexpr float kSizeStep = 1.1f;
constexpr double kSizeDelay = 0.4;
// Its scale for each metre it is away, as wide as its first page would be
// (metres), and how far it goes.
constexpr float kSmallest = 0.25f / ChatPage::kFirst.width, kLargest = 1.0f / ChatPage::kFirst.width;
constexpr float kNearest = 0.3f, kFarthest = 6.0f;

bool stickUsed(const HandState& hand) {
  return std::max(std::abs(hand.stickX), std::abs(hand.stickY)) > kStickUsed;
}

// A stick's push toward an end of the range; a value already past it stays.
float pushed(float value, bool more, float rate, float dt, float least, float most) {
  const float next = value * std::pow(rate, more ? dt : -dt);
  return more ? std::max(value, std::min(next, most)) : std::min(value, std::max(next, least));
}

float angleBetween(Quat a, Quat b) {
  return 2 * std::acos(std::min(std::abs((a * conjugate(b)).w), 1.0f));
}

Vec3 middleOf(const Mat4& pose) { return transformPoint(pose, {}); }

// On the way from one pose to another, for `seconds`.
Mat4 eased(const Mat4& from, const Mat4& to, double since, double now, double seconds) {
  const float part = static_cast<float>(std::min((now - since) / seconds, 1.0));
  if (part >= 1) return to;
  const float way = part * part * (3 - 2 * part);
  const Vec3 start = middleOf(from);
  return translation(start + (middleOf(to) - start) * way) *
         rotation(slerpShortest(quatFromRotation(from), quatFromRotation(to), way));
}

// Where the tablet stays, let go there: turned to the viewer if it can't be
// read as it is.
Mat4 resting(const Mat4& pose, Vec3 head, Quat headRotation) {
  const Vec3 middle = middleOf(pose), headUp = transformDir(rotation(headRotation), {0, 1, 0});
  Mat4 facing;
  if (!facingBasis(normalize(head - middle), headUp.y < std::cos(kUpright) ? headUp : Vec3{0, 1, 0}, facing) ||
      angleBetween(quatFromRotation(pose), quatFromRotation(facing)) < kUnreadable)
    return pose;
  return translation(middle) * facing;
}

}  // namespace

ScreenSurface ChatPlace::surface(Vec3 head) const {
  ScreenPlacement placement;
  placement.size.distance = length(middleOf(pose) - head);
  placement.size.height = height();
  placement.size.curve = 0;
  placement.anchorPosition = transformPoint(pose, {0, 0, placement.size.distance});
  placement.anchorRotation = rotation(quatFromRotation(pose));
  return {placement, {width() / height()}};
}

bool ChatGrab::reaches(const HandState& hand, const ChatPlace& place) {
  const Mat4 toTablet = transposedRotation(place.pose);
  const Vec3 at = transformDir(toTablet, hand.aimPosition - middleOf(place.pose));
  const Vec3 dir = transformDir(toTablet, hand.pointDir);
  const auto nearest = [&](Vec3 p) {  // the tablet's point
    const float x = place.width() / 2, y = place.height() / 2;
    return Vec3{std::clamp(p.x, -x, x), std::clamp(p.y, -y, y), 0};
  };
  if (length(at - nearest(at)) < kTouch) return true;
  // From where the ray meets the tablet's plane, the ray's point nearest the
  // tablet and the tablet's nearest the ray, in turns: near its edge is enough,
  // however it is turned.
  Vec3 target = at.z * dir.z < 0 ? nearest(at - dir * (at.z / dir.z)) : Vec3{}, passes;
  float distance = 0;
  for (int i = 0; i < 8; ++i) {
    distance = std::max(dot(target - at, dir), 0.0f);
    passes = at + dir * distance;
    target = nearest(passes);
  }
  return length(passes - target) < distance * std::tan(kBeside);
}

bool ChatGrab::moved(const HandAt& from, const HandState& hand) {
  return length(hand.aimPosition - from.position) > kMove ||
         angleBetween(hand.aimOrientation, from.orientation) > kTurn;
}

bool ChatGrab::offers(const HandState& hand, const HandAt& here, bool reached, double now) {
  auto& tracked = tracked_[here.hand];
  if (!tracked) tracked = Tracked{here, now - kRestSeconds, {}};
  if (moved(tracked->at, hand)) {
    tracked->at = here;
    tracked->moved = now;
  }
  if (!reached) tracked->since.reset();
  else if (!tracked->since) tracked->since = now;
  return tracked->since && now >= *tracked->since + kPassSeconds && now < tracked->moved + kRestSeconds;
}

void ChatGrab::pickUp(const HandAt& from, Until until, const Frame& frame, const ChatPlace& place) {
  held_ = Held{from.hand, until, poseInverse(from.position, from.orientation) * place.pose,
               place.pose, frame.now, place.pose};
  pressed_.reset();
  settling_.reset();
}

void ChatGrab::letGo(const Frame& frame, const ChatPlace& place) {
  settling_ = Settling{place.pose, held_->rest, frame.now};
  held_.reset();
}

void ChatGrab::update(const JobInput& jobs, const ControllerState& raw, const Frame& frame,
                      ControlInput& controls, ChatPlace& place) {
  const ControllerState& input = jobs.state;
  offered_ = false;
  for (int h = 0; h < 2; ++h) {
    const HandState& hand = input.hands[h];
    onChat_[h] &= hand.select && !hand.selectPressed;
    if (!hand.poseValid) {
      tracked_[h].reset();
      continue;
    }
    const HandAt here{h, hand.aimPosition, hand.aimOrientation};
    const bool reached = frame.visible && !frame.onMenu[h] && this->hand() != h && reaches(hand, place);
    if (reached && hand.gripPressed) pressed_ = here;
    const bool pressing = pressed_ && pressed_->hand == h;
    offered_ |= offers(hand, here, reached && (pressing || !hand.controls), frame.now);
  }
  if (pressed_) {
    const int h = pressed_->hand;
    const HandState& hand = input.hands[h];
    // Either hand's stick goes with a grip.
    if (!hand.grip || (hand.controls & ~controlBit(Control::Grip)) || stickUsed(input.hands[0]) ||
        stickUsed(input.hands[1])) {
      pressed_.reset();
    } else if (hand.poseValid && (held_ || moved(*pressed_, hand))) {
      pickUp(*pressed_, Until::GripUp, frame, place);
      controls.take(h);
    }
  }
  const auto pickUpNow = [&](int h, Until until) {
    const HandState& hand = input.hands[h];
    if (hand.poseValid) pickUp({h, hand.aimPosition, hand.aimOrientation}, until, frame, place);
  };
  if (const int h = jobs.pressedBy(Job::ChatHold); h >= 0) pickUpNow(h, Until::ButtonUp);
  if (const int h = jobs.pressedBy(Job::ChatCarry); h >= 0) {
    if (hand() == h) letGo(frame, place);
    else pickUpNow(h, Until::NextPress);
  }
  if (held_ && ((held_->until == Until::GripUp && !raw.hands[held_->hand].grip) ||
                (held_->until == Until::TriggerUp && (!frame.menuOpen || !input.hands[held_->hand].select)) ||
                (held_->until == Until::ButtonUp && !jobs.isHeld(Job::ChatHold, held_->hand))))
    letGo(frame, place);
  if (settling_) {
    place.pose = eased(settling_->from, settling_->to, settling_->since, frame.now, kSettleSeconds);
    if (frame.now >= settling_->since + kSettleSeconds) settling_.reset();
  }
  if (frame.menuOpen) {
    offered_ = pressed_.has_value();
    corner_ = {};
  }
  if (frame.menuOpen && frame.headValid && frame.visible) trigger(input, frame, place);
  else stretch_.reset();
  if (held_ && held_->until != Until::GripUp) controls.takeStick(held_->hand);
  if (!frame.headValid) return;
  if (held_ && raw.hands[held_->hand].poseValid) follow(raw.hands[held_->hand], frame, place);
  resize(jobs, frame, place);
}

void ChatGrab::trigger(const ControllerState& input, const Frame& frame, ChatPlace& place) {
  if (held_ || (stretch_ && !input.hands[stretch_->hand].select)) stretch_.reset();
  const ScreenSurface surface = place.surface(frame.head);
  float x, y;
  for (int h = 0; h < 2; ++h) {
    const HandState& hand = input.hands[h];
    // With a grip the trigger is the volume. A press stays with what it began on.
    if (!hand.poseValid || hand.grip || frame.onMenu[h] || (hand.select && !hand.selectPressed) ||
        !surface.hit(hand.aimPosition, hand.pointDir, x, y))
      continue;
    const ScreenCorner corner = cornerAt(surface, x, y);
    if (!corner.valid() && (std::abs(x) > place.width() / 2 || std::abs(y) > place.height() / 2)) continue;
    onChat_[h] = true;
    if (held_ || stretch_) continue;
    offered_ = true;
    if (!corner_.valid()) corner_ = corner;
    if (!hand.selectPressed) continue;
    if (corner.valid()) {
      settling_.reset();
      stretch_ = Stretch{h, corner, corner.sx * place.width() / 2 - x, corner.sy * place.height() / 2 - y};
    } else {
      pickUp({h, hand.aimPosition, hand.aimOrientation}, Until::TriggerUp, frame, place);
    }
  }
  if (stretch_) {
    const auto& [h, corner, fromX, fromY] = *stretch_;
    offered_ = true;
    corner_ = corner;
    const HandState& hand = input.hands[h];
    if (hand.poseValid && surface.hit(hand.aimPosition, hand.pointDir, x, y)) {
      const ChatPlace was = place;
      // From the opposite corner to where this one is wanted.
      const auto units = [&](float metres) { return static_cast<int>(std::lround(metres / place.scale)); };
      place.page = ChatPage::clamped({units(corner.sx * (x + fromX) + was.width() / 2),
                                      units(corner.sy * (y + fromY) + was.height() / 2)});
      place.pose = place.pose * translation({corner.sx * (place.width() - was.width()) / 2,
                                             corner.sy * (place.height() - was.height()) / 2, 0});
    }
  }
}

void ChatGrab::resize(const JobInput& jobs, const Frame& frame, ChatPlace& place) {
  const auto does = [&](Job job) { return jobs.wasPressed(job) || jobs.held[static_cast<int>(job)] != 0; };
  const bool larger = does(Job::ChatLarger);
  if (!larger && !does(Job::ChatSmaller)) {
    sizing_.reset();
    return;
  }
  const bool pressed = jobs.wasPressed(larger ? Job::ChatLarger : Job::ChatSmaller);
  if (pressed) sizing_ = frame.now;
  if (!sizing_ || (!pressed && frame.now < *sizing_ + kSizeDelay)) return;
  const float distance = length(middleOf(place.pose) - frame.head);
  place.scale = pushed(place.scale, larger, pressed ? kSizeStep : kSizeRate, pressed ? 1 : frame.dt,
                       kSmallest * distance, kLargest * distance);
}

void ChatGrab::follow(const HandState& hand, const Frame& frame, ChatPlace& place) {
  Mat4 pose = poseMatrix(hand.steadyPosition, hand.steadyOrientation) * held_->inHand;
  const Vec3 fromHead = middleOf(pose) - frame.head;
  const float distance = length(fromHead);
  const StickDirections stick = stickDirections(hand);
  if (stick.right || stick.left)
    place.scale = pushed(place.scale, stick.right, kSizeRate, frame.dt, kSmallest * distance,
                         kLargest * distance);
  if (stick.up || stick.down) {
    const float by = pushed(distance, stick.up, kDistanceRate, frame.dt, kNearest, kFarthest) / distance;
    pose = translation(fromHead * (by - 1)) * pose;
    place.scale *= by;
    held_->inHand = poseInverse(hand.steadyPosition, hand.steadyOrientation) * pose;
  }
  place.pose = eased(held_->from, pose, held_->since, frame.now, kCatchUpSeconds);
  held_->rest = resting(place.pose, frame.head, frame.headRotation);
}
