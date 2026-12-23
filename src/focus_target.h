// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "autofocus.h"
#include "eye_state.h"
#include "xmath.h"

// What the automatic focus is aimed by, as the menu tells it.
enum class TargetStatus {
  Head,           // head direction chosen
  Eyes,           // eye tracking chosen and following the eyes
  EyesHolding,    // ... gaze lost a moment ago (a blink): the depth is held
  EyesFallback,   // ... gaze lost for longer: head direction until it is back
  EyesInactive,   // ... the gaze input is not delivering (permission, tracker off)
  EyesUnsupported,  // ... the runtime or headset has no eye tracking: head direction
};

// Picks the focus target each frame: the head's forward direction, or the
// eye gaze converted into head axes. Through a short gaze loss the last gaze
// direction is kept and no depth is measured, so a blink changes nothing;
// after that the target glides to the head direction, and back to the gaze
// once it has been tracked steadily again. The gaze is smoothed with a One
// Euro filter; only the target is smoothed, never the rendering pose. The
// chosen mode itself is never changed here.
class FocusTargetSelector {
 public:
  FocusTarget update(bool eyeTracking, const GazeState& gaze, Quat head, double now);
  TargetStatus status() const { return status_; }

 private:
  void smooth(Vec3 g, double time);

  enum class Phase { Head, Following, Holding, Fallback, Reacquiring };
  Phase phase_ = Phase::Head;
  TargetStatus status_ = TargetStatus::Head;
  Vec3 gaze_ = {0.0f, 0.0f, -1.0f};    // smoothed gaze, head axes
  Vec3 raw_, velocity_;                // the last sample, and the filtered rate (per second)
  double sampleAt_ = -1;               // the last sample's time
  Vec3 target_ = {0.0f, 0.0f, -1.0f};  // what was handed out last
  Vec3 blendFrom_ = {0.0f, 0.0f, -1.0f};
  double since_ = 0;  // when the current phase began
  double last_ = -1;
};

// For the menu: why the eyes don't aim the focus though they were chosen to,
// where the viewer can do something about it. Empty otherwise.
const char* targetNotice(TargetStatus status);
