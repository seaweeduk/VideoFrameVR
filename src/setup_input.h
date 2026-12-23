// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_state.h"
#include "user_presence.h"
#include "xmath.h"

#include <cstdint>

class ControlInput;
class Menu;
class SetupIntro;
class SetupPlacement;
struct ControllerBindings;
struct JobInput;
struct MenuPanels;

// First-run setup's panel and the controllers: placing it (SetupPlacement),
// holding presses during Welcome's intro (SetupIntro), whether a
// controller is seen, and Your controllers' bindings and the buttons held.
// Main thread only.
class SetupInput {
 public:
  SetupInput(Menu& menu, SetupPlacement& placement, SetupIntro& intro, ControlInput& controls)
      : menu(menu), placement(placement), intro(intro), controls(controls) {}

  // Consume through release so a held trigger cannot click through to Welcome.
  void takeIntroPresses(const ControllerState& raw);

  // What else is going on this frame.
  struct Frame {
    double now = 0;
    bool headValid = false;
    Vec3 headPos;
    Quat headRot;
    Presence presence = Presence::Unknown;  // XrContext::userPresence()
    bool bring = false;  // the menu button, recenter, Tab or R: the panel in front of them
    const JobInput* jobs = nullptr;
    uint64_t controlsVersion = 0;  // of the bindings below
    const ControllerBindings* bindings = nullptr;
  };
  // True when the panel opens: that press doesn't click.
  bool update(const Frame& frame, MenuPanels& panel);

 private:
  Menu& menu;
  SetupPlacement& placement;
  SetupIntro& intro;
  ControlInput& controls;
  double controllerSeen_ = -10;  // glfwGetTime() a controller was last tracked
  uint64_t bindingsSeen_ = 0;    // controlsVersion setup has
};
