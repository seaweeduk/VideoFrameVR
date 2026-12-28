// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_state.h"
#include "control_map.h"
#include "flat_screen.h"

#include <optional>
#include <variant>
#include <vector>

// The controllers' hold on the flat screen:
//  - With the menu open, the trigger with the pointer on a corner: the
//    screen grows or shrinks about its centre, the corner following the
//    pointer. A corner's handle shows only while a pointer is on it or it is
//    held. Closing the menu lets go of the corner; the trigger still held
//    doesn't carry the screen until it is pressed again.
//  - The trigger elsewhere off the menu: the screen goes along with the
//    hand around the viewer, upright (uprightFor) and facing them, its
//    distance and elevation kept. Not if that hand's grip is held as the
//    trigger goes down (grip + trigger is a gesture), nor if a gesture takes
//    the trigger.
//  - Stick up/down: its distance, also while a hand carries it; with one
//    grip held, its size, faster the larger it is and the longer the stick
//    is kept pushed. The value's ring shows meanwhile (shown()), as a
//    gesture's does, also at either end of its range.
class ScreenControl {
 public:
  // What else is going on this frame.
  struct Frame {
    Vec3 headUp;       // the viewer's up
    ShownPart shown;   // what of the picture the screen shows
    float dt = 0;      // seconds since the last frame
    double now = 0;    // seconds
    bool menuOpen = false;  // the corners can be taken
    bool onMenu[2] = {false, false};  // each hand's pointer is on the menu
    bool menuHeld = false;            // a grip holds the menu
    bool triggerTaken[2] = {false, false};  // a gesture has each hand's trigger
    bool sticksFree = true;           // stick up/down isn't scrolling a list
  };

  // Each frame while the flat screen shows a picture. True if the screen's
  // size changed.
  bool update(const ControllerState& input, const Frame& frame, ScreenPlacement& screen);
  // Lets go and hides the handle: no flat screen (or no picture) now.
  void reset();

  bool holding() const { return hold_.has_value(); }
  bool carrying() const { return hold_ && std::holds_alternative<Carrying>(hold_->how); }
  int hand() const { return hold_ ? hold_->hand : -1; }  // -1 = none
  // The corner handle to draw, empty for none.
  const std::vector<Quad>& handle() const { return handle_; }
  // A corner, the Size slider or Reset changed the screen's height.
  void showSize(double now) {
    shown_ = GestureValue::ScreenHeight;
    shownAt_ = now;
  }
  // The last screen adjustment (ScreenDistance or ScreenHeight), and
  // when last; Count for none.
  GestureValue shown() const { return shown_; }
  double shownAt() const { return shownAt_; }

 private:
  // Where a pointer meets the screen's surface (ScreenSurface coordinates).
  struct Pointing {
    bool onScreen = false;
    float x = 0, y = 0;
    ScreenCorner corner;
  };

  // Carrying: the hand's pose and the screen's centre at the start, or when
  // a stick last changed the distance.
  struct Carrying {
    Mat4 startInverse;
    Vec3 startCentre;
  };
  // Resizing: the corner, the place it was taken at, the corner's place
  // and the height then.
  struct Resizing {
    ScreenCorner corner;
    Pointing start;
    float startCornerX = 0, startCornerY = 0, startHeight = 0;
  };
  // A hand's trigger holds the screen.
  struct Hold {
    int hand = 0;
    std::variant<Carrying, Resizing> how;
  };

  void takeHold(int hand, const HandState& h, const ScreenSurface& surface,
                const ScreenPlacement& screen);
  static Carrying carryingFrom(const HandState& h, const ScreenPlacement& screen);
  static void carry(const Carrying& carrying, const HandState& h, Vec3 headUp,
                    ScreenPlacement& screen);
  static void resize(const Resizing& resizing, const HandState& h, const ShownPart& shown,
                     ScreenPlacement& screen);

  // The sticks pushed up (1) or down (-1), changing the distance or the
  // height, since then: what speeds them up (HoldBoost).
  struct StickPush {
    int direction = 0;
    GestureValue value = GestureValue::Count;
    double since = 0;
  };

  std::optional<Hold> hold_;
  std::optional<StickPush> push_;
  Pointing pointing_[2];
  std::vector<Quad> handle_;
  GestureValue shown_ = GestureValue::Count;
  double shownAt_ = -1e9;
};
