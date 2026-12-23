// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_state.h"
#include "menu_command.h"
#include "value_adjust.h"
#include "vr_input.h"

#include <optional>

// A value row pointed (its field, − or +): either stick sideways steps it,
// as − and + do, and holding repeats, more steps at a time the longer it is
// held on the same row (value_adjust.h). Until both sticks are let go the
// stick is the value's: it doesn't seek.
class ValueStick {
 public:
  // What else is going on this frame.
  struct Frame {
    double now = 0;
    bool menuOpen = false;
    bool typing = false;        // the keyboard is up: the sticks move its cursor
    bool seeking = false;       // a stick seek is going on (StickSeek::active())
    std::optional<ValueRow> pointed;  // the value row pointed at (Menu::pointedRow())
  };

  // Each frame: how many steps to take the pointed value down (negative)
  // or up, else 0.
  int update(const ControllerState& input, const Frame& frame);

  bool held() const { return held_; }  // the sticks are the value's

 private:
  // The stick held left (-1) or right (1) on a row since then: what speeds
  // it up.
  struct Push {
    int direction = 0;
    ValueRow row;
    double since = 0;
  };

  HoldRepeat less_{adjust::kStickDelay, adjust::kStickRepeat};
  HoldRepeat more_{adjust::kStickDelay, adjust::kStickRepeat};
  std::optional<Push> push_;
  bool held_ = false;
};
