#include "draw_ahead.h"

bool DrawAhead::wanted(const Input& in) const {
  return state_ == State::Quiet && in.reuse && in.due && in.plain;
}

void DrawAhead::drawn() { state_ = State::Drawn; }

void DrawAhead::judged(FrameReuse::Reason reason) {
  if (state_ == State::Drawn) ++(reason == FrameReuse::Same ? total_.shown : total_.redrawn);
  // Overlays: never shown again. The hands and the menu move or change from
  // one frame to the next: a frame drawn ahead with them as they were would
  // be drawn again.
  state_ = reason == FrameReuse::Off || reason == FrameReuse::Overlays || reason == FrameReuse::Hands ||
                   reason == FrameReuse::Menu
               ? State::Moving
               : State::Quiet;
}

std::string DrawAhead::text(const Counts& counts) {
  return "shown=" + std::to_string(counts.shown) + " redrawn=" + std::to_string(counts.redrawn);
}

std::string DrawAhead::report() {
  const std::string line = text({total_.shown - reported_.shown, total_.redrawn - reported_.redrawn});
  reported_ = total_;
  return line;
}

std::string DrawAhead::totals() const { return text(total_); }
