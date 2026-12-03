#include "gaze_correction.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr double kBefore = 0.15;    // seconds before the press that the eyes and the dot rest
constexpr float kGazeRest = 1.0f;   // degrees the gaze may be from its mean in that time
constexpr float kDotRest = 1.5f;    // ... and the dot: pulling the trigger moves the hand
constexpr double kQuick = 0.35;     // a click lasts at most this; longer is a drag or a hold
// Clicks count within 35° of 5° below straight ahead (SteamVR's tracker takes
// its own within 27°).
constexpr float kView = 35.0f, kViewPitch = -5.0f;
constexpr float kMaxStep = 6.0f;    // further than this from the offset so far: not looked at
constexpr float kMost = 3.0f;       // the correction is never larger; clicks saying more: none
constexpr size_t kKept = 16;        // clicks
constexpr double kFade = 30.0;      // seconds in which a click comes to count e times less
constexpr float kHold = 1.0f;       // the offset is held to none, as this many new clicks saying so
constexpr float kClip = 1.5f;       // degrees a click counts beyond the offset so far
constexpr float kEase = 0.3f;       // seconds a change takes to show
constexpr float kNone = 0.01f;      // degrees: less than this is none, exactly
constexpr float kPi = 3.14159265f;

float apart(GazeOffset a, GazeOffset b) { return std::hypot(a.yaw - b.yaw, a.pitch - b.pitch); }

bool within(GazeOffset o, float limit) {
  return std::abs(o.yaw) <= limit && std::abs(o.pitch) <= limit;
}

float clipped(float value, float around) {
  return std::clamp(value, around - kClip, around + kClip);
}

}  // namespace

GazeOffset gazeAngles(Vec3 d) {
  return {std::atan2(d.x, -d.z) * 180 / kPi, std::asin(std::clamp(d.y, -1.0f, 1.0f)) * 180 / kPi};
}

Vec3 applyGazeFit(Vec3 d, const GazeFit& f) {
  if (f.yaw == 0 && f.pitch == 0) return d;  // none: the gaze as it came, to the bit
  const GazeOffset a = gazeAngles(d);
  const float y = (a.yaw + f.yaw) * kPi / 180, p = (a.pitch + f.pitch) * kPi / 180;
  return {std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p)};
}

void GazeCorrection::update(const Input& in) {
  const float dt = last_ < 0 ? 0.0f : static_cast<float>(std::clamp(in.now - last_, 0.0, 0.1));
  last_ = in.now;
  GazeOffset to;
  switch (state_) {
    case State::Following: to = offset(in.now); break;
    case State::StoodDown: break;
  }
  const float eased = 1 - std::exp(-dt / kEase);
  shown_.yaw += (to.yaw - shown_.yaw) * eased;
  shown_.pitch += (to.pitch - shown_.pitch) * eased;
  if (within(to, kNone) && within(shown_, kNone)) shown_ = {};

  Rest& r = history_[next_++ % history_.size()];
  r.at = in.now;
  r.ok = in.gazeGood && in.pointing;
  if (r.ok) {
    r.gaze = gazeAngles(in.gaze);
    r.dot = gazeAngles(in.dot);
  }

  if (in.pressed) {
    pressedAt_ = in.now;
    pending_ = rested(in.now);
  } else if (in.dragged) {
    pending_ = false;
  } else if (pending_ && !in.held) {
    pending_ = false;
    // Let go at once, where it was pressed (the click may have closed the menu).
    const bool moved = in.pointing && apart(gazeAngles(in.dot), pressDot_) > kDotRest;
    if (in.now - pressedAt_ <= kQuick && !moved) learn();
  }
}

// Whether the eyes and the dot were at rest up to the press, and where.
bool GazeCorrection::rested(double now) {
  GazeOffset gaze, dot;
  int n = 0;
  double oldest = now;
  for (const Rest& r : history_) {
    if (r.at < 0 || now - r.at > kBefore) continue;
    if (!r.ok) return false;
    gaze.yaw += r.gaze.yaw;
    gaze.pitch += r.gaze.pitch;
    dot.yaw += r.dot.yaw;
    dot.pitch += r.dot.pitch;
    oldest = std::min(oldest, r.at);
    ++n;
  }
  if (n < 3 || now - oldest < 0.6 * kBefore) return false;
  gaze = {gaze.yaw / n, gaze.pitch / n};
  dot = {dot.yaw / n, dot.pitch / n};
  if (apart(dot, {0, kViewPitch}) > kView) return false;
  for (const Rest& r : history_) {
    if (r.at < 0 || now - r.at > kBefore) continue;
    if (apart(r.gaze, gaze) > kGazeRest || apart(r.dot, dot) > kDotRest) return false;
  }
  pressGaze_ = gaze;
  pressDot_ = dot;
  return true;
}

// The click just made: where the eyes were, the dot, less the gaze.
void GazeCorrection::learn() {
  const GazeOffset off = {pressDot_.yaw - pressGaze_.yaw, pressDot_.pitch - pressGaze_.pitch};
  switch (state_) {
    case State::Following: break;
    case State::StoodDown:
      if (!within(off, kMost)) return;
      follow();
      break;
  }
  const GazeOffset so = offset(pressedAt_);
  if (!within({off.yaw - so.yaw, off.pitch - so.pitch}, kMaxStep)) return;
  clicks_.push_back({pressedAt_, {clipped(off.yaw, so.yaw), clipped(off.pitch, so.pitch)}});
  if (clicks_.size() > kKept) clicks_.erase(clicks_.begin());
  const GazeOffset said = offset(pressedAt_);
  if (!within(said, kMost)) {
    standDown();
    return;
  }
  std::printf("Gaze correction: %+.1f° right, %+.1f° up (%zu clicks)\n", said.yaw, said.pitch,
              clicks_.size());
}

// What the clicks say at `now`: their mean, each counting for less with its
// age, held to none.
GazeOffset GazeCorrection::offset(double now) const {
  double weight = kHold, yaw = 0, pitch = 0;
  for (const Click& c : clicks_) {
    const double w = std::exp(-std::max(now - c.at, 0.0) / kFade);
    weight += w;
    yaw += w * c.counted.yaw;
    pitch += w * c.counted.pitch;
  }
  return {static_cast<float>(yaw / weight), static_cast<float>(pitch / weight)};
}

void GazeCorrection::follow() {
  clicks_.clear();
  state_ = State::Following;
}

void GazeCorrection::standDown() {
  clicks_.clear();
  state_ = State::StoodDown;
  std::printf("Gaze correction: none, the clicks say more than %.0f°\n", kMost);
}

void GazeCorrection::endSitting() {
  pending_ = false;
  history_ = {};
  shown_ = {};
  follow();
}
