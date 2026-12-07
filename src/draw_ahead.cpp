#include "draw_ahead.h"

bool DrawAhead::wanted(const Input& in) const {
  return state_ == State::Quiet && in.reuse && in.due && in.plain;
}

void DrawAhead::drawn() { state_ = State::Drawn; }

void DrawAhead::judged(FrameReuse::Reason reason) {
  if (state_ == State::Drawn) ++(reason == FrameReuse::Same ? total_.shown : total_.redrawn);
  state_ = reason == FrameReuse::Off ? State::Moving : State::Quiet;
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
