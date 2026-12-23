// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "frame_scene.h"
#include "user_presence.h"
#include "vr_space.h"
#include "xmath.h"

#include <optional>
#include <variant>
#include <vector>

class Menu;

// Where first-run setup's panel floats (docs/alpha/first-run.md, "Placement
// and gaze"). Nothing is placed until someone wears the headset
// (XR_EXT_user_presence, else a head that has moved as a head does; on the
// Frame only tracking) and has held still for 0.5 s, or a button is pressed;
// then it is level, 1.5 m ahead, and stays put. Looked away from, an arrow at
// the edge of view points to it, and after 2 s a line says B brings it here:
// it fades out and back in in front. Looking up for 2 s tilts it to face
// them; sitting up levels it again.
class SetupPlacement {
 public:
  struct Frame {
    double now = 0;  // seconds
    bool headValid = false;
    Vec3 headPos;
    Quat headRot;
    Presence presence = Presence::Unknown;  // XrContext::userPresence()
    bool pressed = false;  // any button or key: while waiting, they're wearing it
    bool bring = false;    // B, Tab or recenter: in front of them
  };
  // Places and moves `panel`, opening it once placed.
  void update(const Frame& f, MenuPanels& panel);
  bool waiting() const { return !std::holds_alternative<Placed>(state_); }
  // Fading out or in: nothing to point at meanwhile.
  bool fading() const;
  float opacity() const;
  // The arrow toward it, its label and, after a while, the line about B.
  void addCues(std::vector<OverlayDraw>& overlays, Menu& menu, Vec3 headPos, Quat headRot,
               double now) const;

 private:
  // No head pose yet.
  struct Unseen {};
  // The head watched until it is worn and still: where it started, as of
  // the last frame, and since when it has been still.
  struct Watching {
    Quat first, last;
    double lastAt = 0, stillSince = 0;
    bool moved = false;  // turned like a head since it started
  };
  // Brought in front of them: fading out where it was, then in where it is
  // now, since then.
  struct Fade {
    enum class Way { Out, In };
    Way way = Way::Out;
    double since = 0;
  };
  struct Placed {
    bool tilted = false;                // facing someone lying back
    std::optional<double> pitchSince;  // looking up (or, tilted, ahead) since
    std::optional<double> awaySince;   // looked away from since
    Vec3 front;                         // the panel's, as of the last update
    std::optional<Fade> fade;
  };
  void watch(const Frame& f, MenuPanels& panel);
  void follow(const Frame& f, MenuPanels& panel, Placed& placed);
  void place(const Frame& f, MenuPanels& panel, bool tilted) const;

  std::variant<Unseen, Watching, Placed> state_;
  double now_ = 0;
};
