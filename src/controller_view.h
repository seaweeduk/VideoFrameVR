// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_feel.h"
#include "xmath.h"

#include <optional>

struct FrameScene;
struct MenuPanels;
class XrControllerModels;
class Menu;

// The controllers in the user's hands, shown while the menu is: each where
// it is tracked, its buttons, stick and trigger as they are held, lit by
// the menu. They fade in and out as the menu does, and as a controller is
// picked up or put down. With the menu closed nothing is asked of the
// runtime and nothing is drawn.
class ControllerView {
 public:
  // What else is going on this frame.
  struct Frame {
    double now = 0, easedAt = 0;  // Ease's `now` and `at`
    bool show = false;  // enabled in Settings and the menu is open
    const MenuPanels* panel = nullptr;  // where the menu is: their light
  };

  ControllerView(XrControllerModels& models, const Menu& menu) : models_(models), menu_(menu) {}

  // Each frame before drawing: the scene's controllers and their light.
  void update(FrameScene& scene, const Frame& frame);

 private:
  XrControllerModels& models_;
  const Menu& menu_;
  // The menu's light: while drawn, when it is next sampled; the last
  // sample, and as eased toward it (view_light.h).
  std::optional<double> nextSample_;
  double easedAt_ = 0;
  Vec3 sampledLight_{}, panelLight_{};
  ShownFade fades_[2];  // by hand
};
