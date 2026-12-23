// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "setup_input.h"

#include "controller_guide.h"
#include "controls.h"
#include "menu.h"
#include "setup_intro.h"
#include "setup_placement.h"

#include <cmath>

void SetupInput::takeIntroPresses(const ControllerState& raw) {
  if (!intro.playing()) return;
  for (int h = 0; h < 2; ++h)
    for (int c = 0; c < kControls; ++c)
      if (raw.hands[h].pressed & (1u << c)) controls.consume(h, static_cast<Control>(c));
}

bool SetupInput::update(const Frame& frame, MenuPanels& panel) {
  const double now = frame.now;
  const JobInput& jobs = *frame.jobs;
  const ControllerState& input = jobs.state;
  // Its panel takes B, Tab and recenter (setup_placement.h).
  SetupPlacement::Frame s;
  s.now = now;
  s.headValid = frame.headValid;
  s.headPos = frame.headPos;
  s.headRot = frame.headRot;
  s.presence = frame.presence;
  s.bring = frame.bring;
  s.pressed = s.bring;
  for (const uint8_t hands : jobs.pressed) s.pressed |= hands != 0;
  for (const HandState& h : input.hands) {
    s.pressed |= h.selectPressed || h.gripPressed;
    if (h.poseValid) controllerSeen_ = now;
  }
  if (intro.playing()) s.pressed = s.bring = false;
  const bool waited = placement.waiting();
  placement.update(s, panel);
  menu.setSetupController(now - controllerSeen_ < 1.0);
  // Your controllers: the bindings when they changed, and what is held.
  if (frame.controlsVersion != bindingsSeen_) {
    bindingsSeen_ = frame.controlsVersion;
    menu.setSetupControls(*frame.bindings);
  }
  uint32_t held = 0;
  for (int h = 0; h < 2; ++h) {
    const HandState& g = input.hands[h];
    const bool sideways = std::abs(g.stickX) > 0.5f && std::abs(g.stickX) >= std::abs(g.stickY);
    const bool upDown = std::abs(g.stickY) > 0.5f && std::abs(g.stickY) > std::abs(g.stickX);
    const bool on[] = {g.select, g.grip, jobs.isHeld(Job::Menu, h),
                       jobs.isHeld(Job::PlayPause, h), jobs.isHeld(Job::Recenter, h),
                       sideways, upDown};
    for (int c = 0; c <= kStickUpDown; ++c)
      if (on[c]) held |= heldBit(h, c);
  }
  menu.setSetupHeld(held);
  return waited && !placement.waiting();
}
