// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <cstdint>
#include <optional>

struct FocusInput;
struct FocusOutput;
struct MenuPanels;
struct Settings;

// Where the menu opens (MenuPanels::placeInFrontOf, menuScale): at
// Settings::menuDistance, and over a 3D picture with Settings::menuDepth on,
// a little in front of the nearest thing behind it, no nearer than
// Settings::menuNearest. That is measured once, on the frame the menu is
// asked for (Autofocus, FocusInput::opening); the menu stays where it was
// placed until it is placed again.
class MenuDepth {
 public:
  MenuDepth(MenuPanels& panel, const Settings& settings);

  // Where the menu is asked for: in front of `head` along `orientation`
  // (menuFrame) as `now` saw them; `move` false: where it last was (the head
  // not tracked). `button`: by the menu button (the hints).
  struct Ask {
    Vec3 head;
    Mat4 orientation;
    double now = 0;
    bool move = true;
    bool button = false;
  };
  // Opens the menu there, or moves it there if it is open: from update(),
  // once the picture behind it is measured (a frame or two) or at once if
  // there is nothing to measure.
  void place(const Ask& ask);
  // Asked for and not placed yet.
  bool waiting() const { return waiting_.has_value(); }
  // Not placed after all (the menu button again before it opened).
  void cancel() { waiting_.reset(); }

  // Each frame, before Autofocus::update: asks it to measure behind the
  // menu waiting to be placed, if the picture can be (`estimator`:
  // Autofocus::available()). Forgotten if the menu opened or closed meanwhile.
  void request(FocusInput& in, bool estimator);
  // Whether the picture can be, and is to be (Settings::menuDepth).
  bool measurable(const FocusInput& in, bool estimator) const;

  // After it: the settings and the focus's distances for this frame's
  // placings, and the menu waiting placed once measured or waited for long
  // enough. What was placed this frame, if anything.
  struct Placed {
    bool opened = false;  // the menu was closed
    bool button = false;  // Ask::button
    double waited = 0;    // seconds since it was asked for
  };
  std::optional<Placed> update(const FocusInput& in, const FocusOutput& out);

 private:
  struct Waiting {
    Ask ask;
    bool wasOpen = false;  // the menu when it was asked for
    uint64_t id = 0;       // FocusInput::opening
  };

  MenuPanels& panel_;
  const Settings& settings_;
  uint64_t sequence_ = 0;
  std::optional<Waiting> waiting_;
};
