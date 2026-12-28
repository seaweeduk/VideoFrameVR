// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_depth.h"

#include "autofocus.h"
#include "settings.h"
#include "vr_space.h"

namespace {

// The longest a placing waits for its measurement: a frame at 120 Hz when
// the worker reads the frame's patches straight from Vulkan, a little more
// when GL's readback reaches it a poll later. After that it goes where the
// focus looks.
constexpr double kDirectWait = 0.016, kGlWait = 0.025;

}  // namespace

MenuDepth::MenuDepth(MenuPanels& panel, const Settings& settings) : panel_(panel), settings_(settings) {
  // For placings before the first frame's update (the start page).
  panel_.distance = settings_.menuDistance / 100.0f;
  panel_.nearest = settings_.menuNearest / 100.0f;
}

void MenuDepth::place(const Ask& ask) { waiting_ = Waiting{ask, panel_.open, ++sequence_}; }

void MenuDepth::request(FocusInput& in, bool estimator) {
  if (!waiting_) return;
  if (panel_.open != waiting_->wasOpen) {
    waiting_.reset();
    return;
  }
  if (waiting_->ask.move && measurable(in, estimator)) {
    in.opening = waiting_->id;
    in.menuOrientation = waiting_->ask.orientation;
  }
}

bool MenuDepth::measurable(const FocusInput& in, bool estimator) const {
  return settings_.menuDepth && estimator && in.shown && in.headValid && (in.drawer || in.texture) &&
         stereoCorrectionSupported(in.format);
}

std::optional<MenuDepth::Placed> MenuDepth::update(const FocusInput& in, const FocusOutput& out) {
  panel_.distance = settings_.menuDistance / 100.0f;
  panel_.nearest = settings_.menuNearest / 100.0f;
  const bool measured = !in.noticeRays && out.behindMenu && out.behindMenu->nearest;
  panel_.lookedAt = !settings_.menuDepth || !in.shown ? 0.0f
                    : measured                        ? *out.behindMenu->nearest
                                                      : out.markerDistance;
  if (!waiting_) return std::nullopt;
  const Waiting w = *waiting_;
  const double waited = in.now - w.ask.now;
  const bool measuring = in.opening == w.id;
  if (measuring && !out.behindMenu && waited < (in.drawer ? kDirectWait : kGlWait)) return std::nullopt;
  waiting_.reset();
  if (w.ask.move) panel_.placeInFrontOf(w.ask.head, w.ask.orientation);
  panel_.open = true;
  return Placed{!w.wasOpen, w.ask.button, waited};
}
