// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "frame_reuse.h"

#include <optional>
#include <string>

// Drawing a frame's eye images before the runtime's frame wait, for the
// frame they are due in, instead of after it.
//
// SteamVR's xrBeginFrame puts a wait for the compositor's work in progress
// on the app's GPU queue: eye images submitted after it start only once that
// work is done. While frame reuse leaves the GPU idle between pictures
// (frame_reuse.h), the Steam Frame's GPU clock falls, the compositor's work
// takes longer, and the eyes, slower too, could miss the refresh their
// picture was due at: the picture before stayed a refresh longer, this one a
// refresh less. Drawn ahead, right after the frame before ended, they are
// submitted before that wait and are ready in time.
//
// Only for a video's next picture, or a frame drawn again for its age alone,
// while what is over the picture (subtitles, messages, a menu at rest, the
// controllers) is drawn as it was, and frame reuse could show the frame
// before. The view and parallax use the eyes the runtime predicts for the
// next frame, or in a room a little further along (FrameReuse::roomLead),
// with one more step of the focus glide and the previous overlays. That
// frame shows them as it would show any frame again (FrameReuse::compare), or
// draws its own if the head or the gaze moved too far meanwhile, or anything
// else changed. Also for a frame the head's predicted turn or move, or the
// gaze as it is now, would draw anyway, unless the picture's stereo
// correction follows the head.
class DrawAhead {
 public:
  enum class Cause { Picture, Moved };
  struct Input {
    bool reuse = false;       // frame reuse is on
    // The next frame is drawn: the video's picture is not the one last drawn,
    // or that frame is too old to show again.
    bool due = false;
    // The scene before can be drawn again: its picture ready, nothing in it gone.
    bool plain = false;
    bool headFree = false;  // no stereo correction follows the head
  };
  bool wanted(const Input& in) const;
  // `predicted`: FrameReuse::compare() for the next frame at its predicted eyes.
  static std::optional<Cause> cause(const Input& in, FrameReuse::Reason predicted);
  // Drawn ahead and submitted.
  void drawn(Cause cause);
  // Each frame's choice: Same if it showed the last drawn frame again, else
  // why it drew its own (null frame if it cannot repeat). Returns it, but
  // Same for Gaze if `deferGaze` and the frame before didn't wait already: it
  // shows the last drawn frame once more, and the next frame is drawn ahead
  // with the gaze as it is then.
  FrameReuse::Reason judged(FrameReuse& reuse, const FrameReuse::Frame* frame, bool deferGaze);
  // --timing: frames drawn ahead and shown, and drawn ahead but drawn again,
  // since the last report, or in all.
  std::string report();
  std::string totals() const;

 private:
  // The frame before could not show a frame again (Moving: reuse is off,
  // nothing was drawn to show, or it showed what is never shown again: a GL
  // preview, a loading photo, Show foveation), or drew its own as the hands or the
  // menu changed (Moving too); or else (Quiet); or a frame was drawn ahead
  // for the next one to show, for its picture or as the head or the gaze moved
  // (Drawn...), it waited for the gaze (Deferred), or the head is still
  // moving after a predicted pose was rejected (Rejected).
  enum class State { Moving, Quiet, DrawnForPicture, DrawnMoved, Deferred, Rejected };
  struct Counts {
    unsigned long long shown = 0, redrawn = 0;
    unsigned long long movedShown = 0, movedRedrawn = 0;
  };
  static std::string text(const Counts& counts);

  State state_ = State::Moving;
  Counts total_, reported_;
};
