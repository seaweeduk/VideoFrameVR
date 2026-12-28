// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_page.h"
#include "controller_state.h"
#include "xmath.h"

#include <optional>

class ControlInput;

// Where chat's tablet is and how large.
struct ChatPlace {
  Mat4 pose;        // its middle; it faces along +z
  float width = 0;  // metres
  float height() const { return width * ChatPage::kHeight / ChatPage::kWidth; }
};

// The hands' hold on chat's tablet. Its controls and their numbers are all
// here:
//  - Grip while pointing at the tablet or touching it, then moving the hand,
//    picks it up. Until the hand has moved the grip does what it does
//    elsewhere, and once the trigger, a button or a stick is used first
//    (grip and trigger: volume), it goes on doing that until let go.
//  - Held, the tablet's middle is fixed to the hand, and it turns to face
//    the viewer. The hand does nothing else (ControlInput::take()).
//  - Meanwhile stick up/down makes it larger or smaller; right/left takes it
//    farther or nearer, looking as large as before.
//  - Letting go leaves it there. The other hand can take it over the same way.
class ChatGrab {
 public:
  struct Frame {
    double now = 0;
    float dt = 0;  // seconds since the last frame
    bool headValid = false;
    Vec3 head;
    Quat headRotation;
    bool onMenu[2] = {false, false};  // each hand's pointer is on the menu, which goes first
    bool visible = false;             // else it can't be picked up
  };
  // Each frame. `input` is what ControlInput made of `raw`, where a hand it
  // took does nothing.
  void update(const ControllerState& input, const ControllerState& raw, const Frame& frame,
              ControlInput& controls, ChatPlace& place);
  std::optional<int> hand() const { return held_ ? std::optional(held_->hand) : std::nullopt; }

 private:
  // A grip went down on the tablet, the hand there; it hasn't moved yet.
  struct Pressed {
    int hand;
    Vec3 position;
    Quat orientation;
  };
  struct Held {
    int hand;
    Vec3 middle;    // the tablet's, as the hand sees it
    Vec3 back, up;  // where the tablet faced as it was picked up ...
    double since;   // ... then
    bool lying;     // the viewer was: up is the head's, not the room's
  };
  static bool reaches(const HandState& hand, const ChatPlace& place);
  static bool moved(const Pressed& from, const HandState& hand);
  void follow(const HandState& hand, const Frame& frame, ChatPlace& place);

  std::optional<Pressed> pressed_;
  std::optional<Held> held_;
};
