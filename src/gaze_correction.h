#pragma once

#include "xmath.h"

#include <array>
#include <vector>

// A direction in head axes as angles in degrees, yaw to the right and pitch
// up, or a difference between two of them.
struct GazeOffset {
  float yaw = 0, pitch = 0;
};
GazeOffset gazeAngles(Vec3 direction);

// What to add to a gaze's yaw and its pitch, in degrees.
struct GazeFit {
  float yaw = 0, pitch = 0;
};
Vec3 applyGazeFit(Vec3 direction, const GazeFit& fit);

// Learns how far the eye tracker is off from clicks in the menu (ours): at a
// quick click on a button, with the eyes and the pointer at rest just before
// it, the eyes are taken to be on the pointer's dot, and the gap between that
// and the gaze as the tracker's error.
//
// SteamVR corrects its tracker itself, with a turn and a stretch for each
// eye, and fits them again all the time: from how the eyes move while an app
// runs as well as from clicks on its dashboard. What is left of the error
// moves by degrees within a minute, and nothing tells an app when. So only
// the last clicks count, each for less as it ages (kFade), and with no new
// ones the correction goes back to none. Nothing is kept from one launch to
// the next, nor after the headset comes off or the dashboard opens.
//
// The correction is one small offset for the whole view, the clicks' mean
// held to none: a click counts for at most kClip degrees more than the
// offset so far says, so one that was not looked at cannot pull it far. It
// is never more than kMost degrees. When the clicks' mean passes that on
// either axis, the learner stands down, and the correction goes to none
// until a click finds the tracker within kMost again: errors that large
// have been SteamVR's correction gone wrong, by far more than this can put
// right, and following one moved the gaze wrongly away from the menu.
class GazeCorrection {
 public:
  struct Input {
    double now = 0;
    bool gazeGood = false;  // a tracked sample this frame
    Vec3 gaze;              // ... as the tracker gives it, head axes
    bool pointing = false;  // the pointer is on the menu
    Vec3 dot;               // ... its dot, head axes, seen from between the eyes
    bool pressed = false;   // the trigger went down on a button (not a slider or a rating)
    bool held = false;      // the trigger is down
    bool dragged = false;   // ... and the menu took it as a drag (a list, a rating): no click
  };
  void update(const Input& in);
  // The headset came off or the app lost input focus: starts over.
  void endSitting();
  // What to add to the tracker's gaze now; changes are eased in.
  GazeFit fit() const { return {shown_.yaw, shown_.pitch}; }

 private:
  enum class State {
    Following,  // the offset the last clicks say is used
    StoodDown,  // they said more than kMost: none, until a click is within it
  };
  struct Click {
    double at = 0;
    GazeOffset counted;  // the dot's angles minus the gaze's, as far as it counted then (kClip)
  };
  struct Rest {
    double at = -1;
    bool ok = false;
    GazeOffset gaze, dot;
  };

  bool rested(double now);
  void learn();
  GazeOffset offset(double now) const;
  void follow();
  void standDown();

  State state_ = State::Following;
  std::vector<Click> clicks_;  // the last ones, newest last
  GazeOffset shown_;           // the offset in use, eased
  std::array<Rest, 32> history_;
  size_t next_ = 0;
  bool pending_ = false;  // a press that may yet be a quick click
  double pressedAt_ = 0;
  GazeOffset pressGaze_, pressDot_;
  double last_ = -1;
};
