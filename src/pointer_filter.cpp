// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "pointer_filter.h"

#include "menu_feel.h"

#include <cmath>

namespace {

constexpr double kMaxGap = 0.1;  // seconds between samples; longer starts again
constexpr float kPi = 3.14159265f;

}  // namespace

PointerFilter::Aim PointerFilter::update(const Aim& aim, double seconds) {
  const Vec3& p = aim.position;
  const Quat& q = aim.orientation;
  if (!std::isfinite(p.x + p.y + p.z + q.x + q.y + q.z + q.w)) {
    reset();  // a bad sample is never kept
    return aim;
  }
  const MenuFeel& feel = menuFeel();
  const double gap = seconds - at_;
  if (gap == 0 && at_ >= 0) return steady_;  // the same sample again
  const bool fresh = at_ < 0 || !(gap > 0 && gap <= kMaxGap) || feel.pointMinCutoff <= 0;
  at_ = seconds;
  if (fresh) {
    steady_ = aim;
    moving_ = turning_ = {};
    return steady_;
  }
  const float dt = static_cast<float>(gap);
  auto alpha = [dt](double cutoff) {
    return dt / (dt + 1 / (2 * kPi * static_cast<float>(cutoff)));
  };
  // The part of the way to the raw aim that is gone now. The rate is from the
  // steadied one, not the last raw one, as SteamVR's overlay filter does:
  // noise alone barely opens it.
  auto part = [&](Vec3 way, Vec3& speed) {
    speed = speed + (way * (1 / dt) - speed) * alpha(feel.pointSpeedCutoff);
    return alpha(feel.pointMinCutoff + feel.pointBeta * length(speed));
  };
  const Vec3 way = p - steady_.position;
  steady_.position = steady_.position + way * part(way, moving_);
  const Quat turn = q * conjugate(steady_.orientation);
  const Vec3 turned = Vec3{turn.x, turn.y, turn.z} * (turn.w < 0 ? -2.0f : 2.0f);  // radians, for a small one
  steady_.orientation = slerpShortest(steady_.orientation, q, part(turned, turning_));
  return steady_;
}
