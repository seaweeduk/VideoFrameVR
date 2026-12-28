// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_guide.h"
#include "frame_scene.h"
#include "xmath.h"

#include <bitset>
#include <vector>

class ChatTablet;
struct MenuCommand;
struct Settings;

// Each hint shows once, unless its control was used first.
class Hints {
 public:
  Hints(Settings& settings, bool setupForced);
  void begin();  // setup ended, or Show hints turned back on
  bool handle(const MenuCommand& command);
  bool showing() const { return showing_ != Hint::Count; }
  bool any(bool holdingChat, bool seatPickerOpen) const;
  void volumeChanged() { volumeDue_ = true; }  // on the strip
  void heightSliderChanged() { heightInput_ = HeightInput::Slider; }
  void heightShortcutUsed() { heightInput_ = HeightInput::Shortcut; }

  struct Frame {
    double now = 0;
    bool allowed = false;
    bool menuOpen = false;
    bool menuPressed = false;
    bool volumeTwisted = false;
    bool seatPickerOpen = false;
    bool changingSeat = false;
    bool dragging = false;
    Hint held = Hint::Count;       // the stick can adjust this now
    Hint stickUsed = Hint::Count;
  };
  static const ControllerBindings::Twist* volumeTwist(const ControllerBindings& bindings);
  // The hint that starts this frame, else Hint::Count.
  Hint update(const Frame& f, const ControllerBindings& bindings);
  void addTo(std::vector<OverlayDraw>& overlays, const Texture* texture, int width, int height,
             Vec3 headPos, Quat headRot, double now, const ChatTablet& chat) const;

 private:
  bool pending(Hint hint) const { return pending_[static_cast<int>(hint)]; }
  void store();
  Settings& settings_;
  bool setupForced_;
  std::bitset<kHints> pending_;
  Hint showing_ = Hint::Count;
  double shownAt_ = 0, nextAt_ = 0;
  Hint held_ = Hint::Count;
  double heldSince_ = 0;
  bool menuWasOpen_ = false;
  bool volumeDue_ = false;
  enum class HeightInput { None, Slider, Shortcut };
  HeightInput heightInput_ = HeightInput::None;
};
