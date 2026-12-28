// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_page.h"
#include "controller_state.h"
#include "flat_screen.h"
#include "xmath.h"

#include <cstdint>
#include <optional>

class ControlInput;
struct JobInput;

// Where chat's tablet is and how large.
struct ChatPlace {
  Mat4 pose;        // its middle; it faces along +z
  float scale = 0;  // metres for one of the page's layout pixels
  ChatPage::Size page = ChatPage::kFirst;
  float width() const { return scale * page.width; }
  float height() const { return scale * page.height; }
  ScreenSurface surface(Vec3 head) const;
};

// The hands' hold on chat's tablet. Its controls and their numbers are all
// here:
//  - Grip while pointing at the tablet or touching it, then moving the hand,
//    picks it up. Until the hand has moved the grip does what it does
//    elsewhere, and once the trigger, a button or a stick is used first
//    (grip and trigger: volume), it goes on doing that until let go.
//  - Where a grip would do that, a hand that moves is offered it, but not one
//    that only passes. A hand that then rests there isn't any more until it
//    moves again; its grip still picks the tablet up.
//  - Held, the tablet moves and turns with the hand's steadied aim as if fixed
//    to it. Held by grip, the hand does nothing else (ControlInput::take()).
//  - Meanwhile stick up/down takes it farther from the viewer or nearer,
//    looking as before; right/left makes it larger or smaller.
//  - Letting go leaves it there, as it is turned. Only if it can't be read
//    that way it turns to the viewer. The other hand takes it over as its grip
//    goes down.
//  - With the menu open, pointing at the page shows its four handles. The
//    trigger picks it up at once, except on a handle: that corner follows
//    the pointer, the one opposite stays, and the page has more room or less
//    for the same text. Closing the menu lets go.
//  - The buttons' jobs: Job::ChatHold has it in the hand while held,
//    Job::ChatCarry from one press to the next, both at once and from where
//    it is, without pointing at it. The hand's stick is the tablet's
//    meanwhile, its other buttons do what they always do.
//    Job::ChatLarger and ChatSmaller size it, in a hand or not.
class ChatGrab {
 public:
  struct Frame {
    double now = 0;
    float dt = 0;  // seconds since the last frame
    bool headValid = false;
    Vec3 head;
    Quat headRotation;
    bool onMenu[2] = {false, false};  // each hand's pointer is on the menu, which goes first
    bool visible = false;             // else a hand can't take it
    bool menuOpen = false;            // the trigger can take the page or a corner
  };
  // Each frame. `jobs` is what ControlInput made of `raw`, where a hand it
  // took does nothing.
  void update(const JobInput& jobs, const ControllerState& raw, const Frame& frame,
              ControlInput& controls, ChatPlace& place);
  std::optional<int> hand() const { return held_ ? std::optional(held_->hand) : std::nullopt; }
  bool offered() const { return offered_; }
  // With the menu open it points at chat, or a press that began there is still down.
  bool onChat(int hand) const { return onChat_[hand]; }
  std::optional<int> stretching() const { return stretch_ ? std::optional(stretch_->hand) : std::nullopt; }
  ScreenCorner corner() const { return corner_; }  // the handle to highlight
  bool active() const { return held_ || settling_ || sizing_ || stretch_; }  // its place or size is changing
  // Where the tablet, there now, stays if nothing holds it any more.
  Mat4 rest(const Mat4& pose) const { return held_ ? held_->rest : settling_ ? settling_->to : pose; }

 private:
  struct HandAt {
    int hand;
    Vec3 position;
    Quat orientation;
  };
  // A tracked hand, to tell whether it is offered the tablet.
  struct Tracked {
    HandAt at;                    // since its last move ...
    double moved;                 // ... then
    std::optional<double> since;  // a grip would pick the tablet up
  };
  enum class Until : uint8_t { GripUp, TriggerUp, ButtonUp, NextPress };
  struct Held {
    int hand;
    Until until;
    Mat4 inHand;    // the tablet's pose, as the hand sees it
    Mat4 from;      // ... and where it was as it was picked up ...
    double since;   // ... then
    Mat4 rest;      // where it stays if let go now
  };
  // Let go, on the way to where it stays.
  struct Settling {
    Mat4 from, to;
    double since;
  };
  // A trigger holds a corner, this far from where it points.
  struct Stretch {
    int hand;
    ScreenCorner corner;
    float x, y;
  };
  static bool reaches(const HandState& hand, const ChatPlace& place);
  static bool moved(const HandAt& from, const HandState& hand);
  bool offers(const HandState& hand, const HandAt& here, bool reached, double now);
  void pickUp(const HandAt& from, Until until, const Frame& frame, const ChatPlace& place);
  void letGo(const Frame& frame, const ChatPlace& place);
  void follow(const HandState& hand, const Frame& frame, ChatPlace& place);
  void trigger(const ControllerState& input, const Frame& frame, ChatPlace& place);
  void resize(const JobInput& jobs, const Frame& frame, ChatPlace& place);

  std::optional<Tracked> tracked_[2];
  bool offered_ = false;
  // Where a grip went down on the tablet; the hand hasn't moved since.
  std::optional<HandAt> pressed_;
  std::optional<Held> held_;  // not both
  std::optional<Settling> settling_;
  std::optional<double> sizing_;  // since when a button sizes it
  std::optional<Stretch> stretch_;
  bool onChat_[2] = {};
  ScreenCorner corner_;
};
