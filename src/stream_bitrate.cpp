// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_bitrate.h"

#include <algorithm>
#include <limits>
#include <utility>

void StreamBitrate::interrupt() {
  if (state_ != State::Refused) state_ = State::Stable;
  next_ = 0;
}

void StreamBitrate::refused(const StreamRequest& from, const StreamRequest& to) {
  if (from.capKbps == to.capKbps && from.adaptive.isPreset() &&
      (!to.adaptive.isPreset() || to.adaptive.kbps > from.adaptive.kbps))
    upgradeAfter_ = std::numeric_limits<double>::infinity();
  else
    state_ = State::Refused;
}

std::optional<StreamQuality> StreamBitrate::sample(const PreparedStream& active, double now,
                                                   double kbps, double buffered, bool waiting, bool idle) {
  const auto bytes = active.received ? active.received->load(std::memory_order_relaxed) : 0;
  const auto received = bytes - std::exchange(bytes_, bytes);
  const double elapsed = now - std::exchange(last_, now);
  if (!next_ || now > next_ + 2) {
    state_ = State::Stable;
    next_ = now + (active.received ? 1 : 2);
    return {};
  }
  if (active.received) kbps = received * .008 / elapsed;
  next_ = now + 1;
  const auto& request = active.request;
  double top = active.sourceKbps;
  if (request.capKbps && (!top || request.capKbps < top)) top = request.capKbps;
  const double current = request.adaptive.isPreset() ? request.adaptive.kbps : top;
  const auto& choices = active.choices.qualities;

  // A low reading alone is normal between segments or when the cache is
  // full. Require a shrinking reserve or a cache pause before moving down.
  if (waiting || (!idle && buffered < 12 && (state_ == State::Draining || (kbps > 0 && kbps < current)))) {
    if (state_ != State::Draining) {
      state_ = State::Draining;
      since_ = now;
      buffer_ = buffered;
      samples_ = 0;
      total_ = 0;
      // The first interval can straddle a sharp drop. Use the next
      // two complete byte-counter intervals to size the replacement.
      if (active.received && !waiting) return {};
    }
    // Native HLS can report adjacent segment reads together. Average
    // over a segment while we still have time in hand.
    total_ += kbps;
    ++samples_;
    const bool hls = active.output.mode != StreamMode::DirectPlay;
    if (hls) buffer_ = std::max(buffer_, buffered);
    if (now - since_ < (waiting ? 1 : active.received ? 2 : 4)) return {};
    const double rate = total_ / samples_;
    const bool slow = rate < current * (waiting ? 1.1 : .9);
    // HLS adds playable time in bursts even with continuous byte counts.
    // Allow a four-second segment plus one sample of jitter below the peak
    // unless we're close to empty. Count the mean as one sample so a later
    // drop is sized from recent delivery.
    if (hls && slow && !waiting && buffered > 2 && buffer_ - buffered < 5) {
      total_ = rate;
      samples_ = 1;
      return {};
    }
    state_ = State::Stable;
    // A cache pause at startup can just be the first block filling.
    if (!slow || (!waiting && buffered > buffer_ - .5)) return {};
    StreamQuality best, lowest;
    for (auto q : choices) {
      if (!q.isPreset() || q.kbps >= current) continue;
      if (!lowest.isPreset() || q.kbps < lowest.kbps) lowest = q;
      if (q.kbps <= .8 * rate && q.kbps > best.kbps) best = q;
    }
    if (best.isPreset()) return best;
    if (lowest.isPreset()) return lowest;
    return {};
  }

  // Keep a larger margin on the way up. A burst can't lift the average of
  // both recovery windows. Remove the temporary ceiling altogether
  // once the normal Automatic route fits again.
  if (!request.adaptive.isPreset() || now < upgradeAfter_ || buffered < 8 || kbps < current * 1.5) {
    state_ = State::Stable;
    return {};
  }
  if (state_ != State::Recovering) {
    state_ = State::Recovering;
    samples_ = 0;
    total_ = 0;
  }
  total_ += kbps;
  constexpr int window = 4;
  if (++samples_ == window) firstWindow_ = std::exchange(total_, 0.) / window;
  if (samples_ < window * 2) return {};
  state_ = State::Stable;
  const double budget = std::min(firstWindow_, total_ / window) * .7;
  StreamQuality best;
  if (!top || top > budget) {
    for (auto q : choices)
      if (q.isPreset() && q.kbps > current && q.kbps <= budget && q.kbps > best.kbps) best = q;
    if (!best.isPreset()) return {};
  }
  // If this upgrade proves short-lived, drop immediately but don't
  // probe upwards again on the next few swings of the same connection.
  upgradeAfter_ = now + 60;
  return best;
}
