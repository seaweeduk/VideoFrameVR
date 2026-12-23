// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "setup_placement.h"

#include "menu.h"
#include "platform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr float kDegree = kPi / 180;
constexpr double kStill = 0.5;              // seconds held still before it is placed
constexpr float kStillSpeed = 15 * kDegree;  // per second: still enough
constexpr float kHeadTurn = 10 * kDegree;    // turned since start: a head, not a headset on a desk
constexpr float kAway = 45 * kDegree, kBack = 35 * kDegree;  // off the line of sight
constexpr double kHintAfter = 2;
constexpr float kLyingBack = 40 * kDegree, kSittingUp = 25 * kDegree;  // looking up
constexpr double kLyingAfter = 2, kSittingAfter = 1;
constexpr double kFade = 0.2;  // seconds out, and as long in
// The cues hang this far in front of the eyes, as the messages' (notices.h),
// sized as the prototype draws them at 1.5 m; the arrow out at about these
// angles.
constexpr float kNear = 0.7f, kCueScale = kNear / 1.5f / 1000;
constexpr float kEdgeX = 0.53f, kEdgeY = 0.36f;  // tangents: 28° across, 20° up or down

float angleBetween(Quat a, Quat b) {
  const float d = std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
  return 2 * std::acos(std::min(1.0f, d));
}

Vec3 forward(Quat q) { return transformDir(rotation(q), {0.0f, 0.0f, -1.0f}); }

}  // namespace

void SetupPlacement::place(const Frame& f, MenuPanels& panel, bool tilted) const {
  panel.placeInFrontOf(f.headPos, tilted ? menuFrame(f.headRot, false) : headFrame(f.headRot));
}

void SetupPlacement::update(const Frame& f, MenuPanels& panel) {
  if (!f.headValid) return;
  now_ = f.now;
  if (std::holds_alternative<Unseen>(state_)) state_ = Watching{f.headRot, f.headRot, f.now, f.now};
  if (Placed* placed = std::get_if<Placed>(&state_))
    follow(f, panel, *placed);
  else
    watch(f, panel);
}

void SetupPlacement::watch(const Frame& f, MenuPanels& panel) {
  Watching& w = std::get<Watching>(state_);
  const double dt = f.now - w.lastAt;
  if (dt > 0 && angleBetween(w.last, f.headRot) / dt > kStillSpeed) w.stillSince = f.now;
  w.last = f.headRot;
  w.lastAt = f.now;
  if (angleBetween(w.first, f.headRot) > kHeadTurn) w.moved = true;
  const bool worn = kStandaloneHeadset || f.presence == Presence::Worn ||
                    (f.presence == Presence::Unknown && w.moved);
  if (!f.pressed && !(worn && f.now - w.stillSince >= kStill)) return;
  std::printf("Setup: placed (%s)\n",
              f.pressed ? "a button" : f.presence == Presence::Worn ? "worn" : "moved, then still");
  panel.open = true;
  place(f, panel, false);
  Placed placed;
  placed.front = panel.front();
  state_ = placed;
}

void SetupPlacement::follow(const Frame& f, MenuPanels& panel, Placed& p) {
  if (p.fade && p.fade->way == Fade::Way::Out && f.now - p.fade->since >= kFade) {
    place(f, panel, p.tilted);
    p.fade = Fade{Fade::Way::In, f.now};
    p.awaySince.reset();
  } else if (p.fade && p.fade->way == Fade::Way::In && f.now - p.fade->since >= kFade) {
    p.fade.reset();
  }
  const Vec3 ahead = forward(f.headRot);
  if (!p.fade) {
    // Lying back (or sitting up again) for a while, or B: out, and back in
    // front of them.
    const float up = std::asin(std::clamp(ahead.y, -1.0f, 1.0f));
    if (p.tilted ? up >= kSittingUp : up <= kLyingBack)
      p.pitchSince.reset();
    else if (!p.pitchSince)
      p.pitchSince = f.now;
    const bool turn = p.pitchSince && f.now - *p.pitchSince >= (p.tilted ? kSittingAfter : kLyingAfter);
    if (turn || f.bring) {
      p.tilted = up > (p.tilted ? kSittingUp : kLyingBack);
      p.pitchSince.reset();
      p.fade = Fade{Fade::Way::Out, f.now};
    }
  }
  p.front = panel.front();
  const Vec3 toPanel = normalize(p.front - f.headPos);
  const float off = std::acos(std::clamp(dot(ahead, toPanel), -1.0f, 1.0f));
  if (!p.awaySince && off > kAway)
    p.awaySince = f.now;
  else if (p.awaySince && off < kBack)
    p.awaySince.reset();
}

bool SetupPlacement::fading() const {
  const Placed* placed = std::get_if<Placed>(&state_);
  return placed && placed->fade;
}

float SetupPlacement::opacity() const {
  const Placed* placed = std::get_if<Placed>(&state_);
  if (!placed || !placed->fade) return 1;
  const float t = std::clamp(static_cast<float>((now_ - placed->fade->since) / kFade), 0.0f, 1.0f);
  switch (placed->fade->way) {
    case Fade::Way::Out: return 1 - t;
    case Fade::Way::In: return t;
  }
  return 1;
}

void SetupPlacement::addCues(std::vector<OverlayDraw>& overlays, Menu& menu, Vec3 headPos,
                             Quat headRot, double now) const {
  const Placed* placed = std::get_if<Placed>(&state_);
  if (!placed || !placed->awaySince || placed->fade) return;
  const Mat4 gaze = rotation(headRot);
  // Toward the panel across the view; from behind, sideways (right if
  // it is straight behind).
  const Vec3 d = transformDir(transposedRotation(gaze), placed->front - headPos);
  float x = d.x, y = d.y;
  if (d.z >= 0) {
    x = std::abs(d.x) < 0.1f * length(d) || d.x > 0 ? 1.0f : -1.0f;
    y = 0;
  }
  const float len = std::sqrt(x * x + y * y);
  if (len <= 0) return;
  x /= len, y /= len;
  const Vec3 at = normalize(Vec3{kEdgeX * x, kEdgeY * y, -1.0f}) * kNear;
  auto add = [&](Menu::SetupCue cue, Vec3 center, float turn) {
    int w = 0, h = 0;
    PanelItem item;
    item.texture = menu.setupCue(cue, w, h);
    if (!item.texture) return 0.0f;
    const Quat roll{0.0f, 0.0f, std::sin(turn / 2), std::cos(turn / 2)};
    item.model = translation(headPos + transformDir(gaze, center)) * gaze * rotation(roll) *
                 scaling(w * kCueScale, h * kCueScale, 1);
    overlays.push_back(item);
    return h * kCueScale;
  };
  const float arrowH = add(Menu::SetupCue::Arrow, at, std::atan2(y, x));
  int w = 0, h = 0;
  menu.setupCue(Menu::SetupCue::Label, w, h);
  add(Menu::SetupCue::Label, at + Vec3{0.0f, -(arrowH + h * kCueScale) / 2, 0.0f}, 0);
  if (now - *placed->awaySince >= kHintAfter)
    add(Menu::SetupCue::Hint, {0.0f, -0.12f, -kNear}, 0);
}
