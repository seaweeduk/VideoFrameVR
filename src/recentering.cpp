// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "recentering.h"

namespace {
constexpr double kCountdownSeconds = 2.0;
}

void Recentering::askNow() { request_ = Asked{}; }

void Recentering::askAfterCountdown(double now) { request_ = CountingDown{now + kCountdownSeconds}; }

void Recentering::anchorAgain() { anchorDue_ = true; }

bool Recentering::update(double now) {
  const auto* countdown = std::get_if<CountingDown>(&request_);
  if (!countdown || now < countdown->until) return false;
  request_ = Asked{};
  return true;
}

std::optional<Recentering::Due> Recentering::take(bool setupRunning) {
  if (std::holds_alternative<Asked>(request_) && !setupRunning) {
    request_ = Idle{};
    anchorDue_ = false;
    return Due::Recenter;
  }
  if (!anchorDue_) return std::nullopt;
  anchorDue_ = false;
  return Due::Anchor;
}

bool Recentering::takeBring() {
  if (!std::holds_alternative<Asked>(request_)) return false;
  request_ = Idle{};
  return true;
}

std::optional<double> Recentering::countdownEnds() const {
  if (const auto* countdown = std::get_if<CountingDown>(&request_)) return countdown->until;
  return std::nullopt;
}
