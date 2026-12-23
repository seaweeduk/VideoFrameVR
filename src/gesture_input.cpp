// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "gesture_input.h"

#include "vr_input.h"

#include <algorithm>
#include <cmath>

namespace {

// The grip as ControlInput leaves it: a consumed one isn't held.
bool held(const HandState& h, Control c) {
  return c == Control::Grip ? h.grip : (h.controls & controlBit(c)) != 0;
}
bool pressed(const HandState& h, Control c) {
  return c == Control::Grip ? h.gripPressed : (h.pressed & controlBit(c)) != 0;
}
bool allHeld(const HandState& h, const Gesture& g) {
  return held(h, g.first) && (g.second == Control::Count || held(h, g.second));
}
uint32_t heldBits(const HandState& h) {
  const uint32_t grip = controlBit(Control::Grip);
  return (h.controls & ~grip) | (h.grip ? grip : 0u);
}

}  // namespace

void GestureInput::update(const ControllerState& input, const GestureMap& map, const ControlMap& buttons,
                          const Frame& frame, ControlInput& taps, Host& host) {
  now_ = frame.now;
  if (held_ && (frame.lost >> held_->hand & 1)) cancel(host);
  for (int h = 0; h < 2; ++h) claimed_[h] &= heldBits(input.hands[h]);

  if (held_) {
    const int hand = held_->hand;
    const Gesture& g = held_->gesture;
    const HandState& h = input.hands[hand];
    bool holding = false;  // its press does its button's held job: the gesture can't be
    for (const Control c : {g.first, g.second})
      holding = holding || (c != Control::Count && taps.holdingJob(hand, c));
    const bool refused = std::holds_alternative<Refused>(held_->phase);
    const bool changing = std::holds_alternative<Changing>(held_->phase);
    if (!allHeld(h, g))
      end(true, host);
    else if (frame.blocked || (!refused && host.why(g.value)) || (!changing && holding))
      end(false, host);
  }

  // A press that completes a gesture's buttons; the one with the most.
  bool started = false;
  for (int i = 0; i < 2 && !frame.blocked; ++i) {
    const HandState& h = input.hands[i];
    if (!h.poseValid || frame.types[i] == ControllerType::Count) continue;
    const Gesture* best = nullptr;
    for (const Gesture& g : map.list(frame.types[i])) {
      if (!(g.hands >> i & 1) || g.movement != Movement::Twist || !allHeld(h, g)) continue;
      if (!pressed(h, g.first) && !(g.second != Control::Count && pressed(h, g.second))) continue;
      if (g.second == Control::Trigger && !pressed(h, Control::Trigger)) continue;
      // The grip first, as a button's job with grip held (ControlInput defers it so).
      if (g.has(Control::Grip) && g.controls() == 2 &&
          !pressed(h, g.first == Control::Grip ? g.second : g.first))
        continue;
      if ((g.has(Control::Grip) || g.has(Control::Trigger)) && frame.onMenu[i]) continue;
      if (taps.holdingJob(i, g.first) || (g.second != Control::Count && taps.holdingJob(i, g.second)))
        continue;
      if (choosingButton(buttons, frame.types[i], i, g) != Control::Count) continue;
      if (!best || g.controls() > best->controls()) best = &g;
    }
    if (!best) continue;
    // One under way gives way only to one of its hand with more buttons, its own among them.
    if (held_) {
      const Gesture& under = held_->gesture;
      if (held_->hand != i || best->controls() <= under.controls() ||
          (best->bits() & under.bits()) != under.bits())
        continue;
      end(false, host);
    }
    claimed_[i] |= best->bits();
    // Its refusal is said once twisted: a tap only does its button's job.
    start(i, *best, h, host.why(best->value));
    started = true;
  }
  if (!held_ || started) return;

  Held& held = *held_;
  const HandState& h = input.hands[held.hand];
  if (!h.poseValid) {
    held.last.reset();
    return;
  }
  if (!held.last) {  // tracked again: it goes on from here, not with the jump
    held.last = h.aimOrientation;
    return;
  }
  float degrees = wristTwist(*held.last, h);
  held.last = h.aimOrientation;
  const GestureValue v = held.gesture.value;
  if (!std::holds_alternative<Changing>(held.phase)) {
    held.twist += degrees;
    if (std::abs(held.twist) <= kDeadZone) return;
    for (const Control c : {held.gesture.first, held.gesture.second})
      if (c != Control::Count) taps.cancelTap(held.hand, c);
    if (Refused* refused = std::get_if<Refused>(&held.phase)) {
      if (refused->why && *refused->why) host.say(refused->why);
      refused->why = nullptr;
      return;
    }
    Changing& c = held.phase.emplace<Changing>();
    degrees = held.twist - std::copysign(kDeadZone, held.twist);
    host.began(v);
    c.value = c.applied = c.seen = c.began = host.read(v);
    host.buzz(held.hand, 0.25f, 0.012);
    shown_ = v;
    shownAt_ = now_;
  }
  Changing& c = std::get<Changing>(held.phase);

  const GestureValueInfo& info = gestureValueInfo(v);
  double least = info.range.least, most = info.range.most;
  host.range(v, least, most);
  const double step = info.range.step;
  const auto snapped = [&](double x) {
    return std::clamp(least + std::round((x - least) / step) * step, least, most);
  };
  // Changed meanwhile: by one of its own sets read back late (the player's
  // volume), those before it too; else by something else (a late library
  // restore), and it goes on from there.
  const double read = host.read(v);
  if (snapped(read) != snapped(c.seen)) {
    const auto own = std::find(c.sent.begin(), c.sent.end(), snapped(read));
    if (own != c.sent.end()) {
      c.sent.erase(c.sent.begin(), own + 1);
    } else if (snapped(read) != c.applied) {
      c.value = c.applied = read;
      c.sent.clear();
    }
  }
  c.seen = read;
  const double hold = kDeadZone * info.perDegree;
  double next = c.value + degrees * info.perDegree;
  if (next >= most) next = c.value > most ? std::min(next, most + hold) : most + hold;
  if (next <= least) next = c.value < least ? std::max(next, least - hold) : least - hold;
  const double to = snapped(next);
  if (to != c.applied) {
    host.write(v, to);
    c.sent.push_back(to);
    if (c.sent.size() > 64) c.sent.pop_front();
    // A detent at each multiple it reaches, a stronger one at an end.
    const double origin = info.centred ? 0.0 : info.range.least;
    const double from = (c.applied - origin) / info.detent, at = (to - origin) / info.detent;
    if (to <= least || to >= most)
      host.buzz(held.hand, 0.3f, 0.020);
    else if (to > c.applied ? std::floor(at) > std::floor(from) : std::ceil(at) < std::ceil(from))
      host.buzz(held.hand, 0.1f, 0.006);
    c.applied = to;
    shownAt_ = now_;  // the ring shows a while after each change, not while the wrist stays
  }
  c.value = next;
  c.history.emplace_back(now_, c.applied);
  while (c.history.size() > 1 && c.history[1].first <= now_ - kReleaseGuard) c.history.pop_front();
}

void GestureInput::cancel(Host& host) {
  if (!held_) return;
  claimed_[held_->hand] |= held_->gesture.bits();
  end(false, host);
}

const Gesture& GestureInput::gesture() const {
  static const Gesture none;
  return held_ ? held_->gesture : none;
}

void GestureInput::start(int hand, const Gesture& g, const HandState& h, const char* refusal) {
  Held& held = held_.emplace();
  held.hand = hand;
  held.gesture = g;
  held.last = h.aimOrientation;
  if (refusal) held.phase = Refused{refusal};
}

void GestureInput::end(bool released, Host& host) {
  if (!held_) return;
  const GestureValue v = held_->gesture.value;
  if (Changing* c = std::get_if<Changing>(&held_->phase)) {
    if (released) {
      // What it was kReleaseGuard ago: the newest kept that old (also from
      // before a frame gap or lost tracking), else as it began.
      double back = c->began;
      for (auto at = c->history.rbegin(); at != c->history.rend(); ++at)
        if (at->first <= now_ - kReleaseGuard) {
          back = at->second;
          break;
        }
      if (back != c->applied) {
        host.write(v, back);
        shownAt_ = now_;
      }
    }
    host.ended(v, released);
  }
  held_.reset();
}
