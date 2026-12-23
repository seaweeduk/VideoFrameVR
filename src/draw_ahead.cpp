// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "draw_ahead.h"

bool DrawAhead::wanted(const Input& in) const {
  return (state_ == State::Quiet || state_ == State::Deferred) && in.reuse && in.plain && (in.due || in.headFree);
}

std::optional<DrawAhead::Cause> DrawAhead::cause(const Input& in, FrameReuse::Reason predicted) {
  if (in.due) return Cause::Picture;
  if (in.headFree &&
      (predicted == FrameReuse::Turn || predicted == FrameReuse::Move || predicted == FrameReuse::Gaze))
    return Cause::Moved;
  return std::nullopt;
}

void DrawAhead::drawn(Cause cause) {
  state_ = cause == Cause::Moved ? State::DrawnMoved : State::DrawnForPicture;
}

FrameReuse::Reason DrawAhead::judged(FrameReuse::Reason reason, bool deferGaze) {
  const bool defer = deferGaze && reason == FrameReuse::Gaze && state_ != State::Moving &&
                     state_ != State::Deferred;
  if (defer) reason = FrameReuse::Same;
  if (state_ == State::DrawnForPicture || state_ == State::DrawnMoved) {
    const bool shown = reason == FrameReuse::Same;
    ++(shown ? total_.shown : total_.redrawn);
    if (state_ == State::DrawnMoved) ++(shown ? total_.movedShown : total_.movedRedrawn);
  }
  // Overlays: never shown again. The hands and the menu move or change from
  // one frame to the next: a frame drawn ahead with them as they were would
  // be drawn again.
  if (defer)
    state_ = State::Deferred;
  else
    state_ = reason == FrameReuse::Off || reason == FrameReuse::Overlays || reason == FrameReuse::Hands ||
                     reason == FrameReuse::Menu
                 ? State::Moving
                 : State::Quiet;
  return reason;
}

std::string DrawAhead::text(const Counts& counts) {
  return "shown=" + std::to_string(counts.shown) + " redrawn=" + std::to_string(counts.redrawn) +
         " moved_shown=" + std::to_string(counts.movedShown) +
         " moved_redrawn=" + std::to_string(counts.movedRedrawn);
}

std::string DrawAhead::report() {
  const std::string line = text({total_.shown - reported_.shown, total_.redrawn - reported_.redrawn,
                                 total_.movedShown - reported_.movedShown,
                                 total_.movedRedrawn - reported_.movedRedrawn});
  reported_ = total_;
  return line;
}

std::string DrawAhead::totals() const { return text(total_); }
