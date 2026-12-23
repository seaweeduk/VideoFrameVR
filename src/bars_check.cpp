// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "bars_check.h"

#include <algorithm>
#include <cstdlib>

namespace {

using bars_level::kAcross;
using bars_level::kBlack;
using bars_level::kPicture;
using bars_level::kStray;
// Picture starts within kInside lines past the black ones (the edge is
// blurred); a dark scene's black top and bottom fade in and don't.
constexpr int kInside = 3;
// Between them, up to kRinging lines of the edge's ringing, which an
// encoder's transform blocks spread into the bar (HEVC's up to 32 lines),
// the more so as keyframes are decoded without the loop filter: as dark as
// black on average (above it by at most kBlack) and lit nowhere (no more
// than kStray of their samples). A dim band of picture is brighter.
constexpr int kRinging = 16;
// Bars are at least this share of the height (width) deep, at most this.
constexpr double kThinnest = 0.02, kDeepest = 0.40;
constexpr int kSamples = 384;  // samples along a line

// Two depths are the same: within two lines and a fiftieth.
bool agree(int a, int b) { return std::abs(a - b) <= 2 + std::max(a, b) / 50; }

// The plane's rows, or its columns, as lines of samples.
struct Lines {
  const LumaPlane& p;
  bool columns;
  int count() const { return columns ? p.width : p.height; }
  int length() const { return columns ? p.height : p.width; }
  int at(int line, int along) const {
    const int x = columns ? line : along, y = columns ? along : line;
    const uint8_t* row = p.data + static_cast<ptrdiff_t>(y) * p.stride;
    return p.bits > 8 ? reinterpret_cast<const uint16_t*>(row)[x] : row[x];
  }
};

EdgeAnswer edgeAnswer(const LumaPlane& p, bool columns) {
  using Kind = EdgeAnswer::Kind;
  const Lines lines{p, columns};
  const int count = lines.count(), length = lines.length();
  const int samples = std::min(kSamples, length);
  const double unit = 1 << (p.bits - 8);
  const double black = p.fullRange ? 0 : 16 * unit;
  const double range = p.fullRange ? (1 << p.bits) - 1 : 219 * unit;
  const double blackMost = black + kBlack * range, pictureLeast = black + kPicture * range;
  const int strays = static_cast<int>(kStray * samples);
  auto along = [&](int i) { return static_cast<int>((2 * i + 1) * int64_t(length) / (2 * samples)); };
  auto blackLine = [&](int line) {
    int above = 0;
    for (int i = 0; i < samples; ++i)
      if (lines.at(line, along(i)) > blackMost && ++above > strays) return false;
    return true;
  };
  auto ringingLine = [&](int line) {
    int lit = 0;
    double above = 0;
    for (int i = 0; i < samples; ++i) {
      const int v = lines.at(line, along(i));
      above += std::max(0.0, v - black);
      lit += v >= pictureLeast;
    }
    return lit <= strays && above <= kBlack * range * samples;
  };
  const int deepest = static_cast<int>(kDeepest * count);
  // Black lines from an end, up to one past the deepest.
  auto depthFrom = [&](int first, int step) {
    int depth = 0;
    while (depth <= deepest && blackLine(first + step * depth)) ++depth;
    return depth;
  };
  const int top = depthFrom(0, 1), bottom = depthFrom(count - 1, -1);
  if (top == 0 || bottom == 0) return {Kind::Reaches};
  if (std::max(top, bottom) > deepest) return {Kind::Nothing};
  // A line of picture: clearly above black across most of it.
  auto lit = [&](int line) {
    int bright = 0;
    for (int i = 0; i < samples; ++i) bright += lines.at(line, along(i)) >= pictureLeast;
    return bright >= kAcross * samples;
  };
  // Where the picture starts past an end's black lines: past the edge's
  // ringing, the first lit line within kInside (the lines between are the
  // edge's blur); -1 if none is.
  auto pictureFrom = [&](int depth, int first, int step) {
    int ringing = 0;
    while (ringing < kRinging && depth + ringing < count / 2 && ringingLine(first + step * (depth + ringing)))
      ++ringing;
    for (int k = ringing; k < ringing + kInside && depth + k < count / 2; ++k)
      if (lit(first + step * (depth + k))) return depth + k;
    return -1;
  };
  const int topPicture = pictureFrom(top, 0, 1), bottomPicture = pictureFrom(bottom, count - 1, -1);
  if (topPicture < 0 || bottomPicture < 0) return {Kind::Nothing};
  // Both ends' pictures start alike, past bars deep enough.
  if (!agree(topPicture, bottomPicture) || std::min(topPicture, bottomPicture) < kThinnest * count)
    return {Kind::Nothing};
  return {Kind::Bars, std::min(topPicture, bottomPicture)};
}

}  // namespace

KeyframeBars keyframeBars(const LumaPlane& luma) {
  return {edgeAnswer(luma, false), edgeAnswer(luma, true)};
}

std::optional<BarDepths> agreedBars(const std::vector<KeyframeBars>& keyframes) {
  auto agreed = [&](EdgeAnswer KeyframeBars::*edge) -> std::optional<int> {
    for (size_t i = 0; i < keyframes.size(); ++i)
      for (size_t j = i + 1; j < keyframes.size(); ++j) {
        const EdgeAnswer &a = keyframes[i].*edge, &b = keyframes[j].*edge;
        if (a.kind == EdgeAnswer::Kind::Bars && b.kind == EdgeAnswer::Kind::Bars &&
            agree(a.depth, b.depth))
          return (std::min(a.depth, b.depth) + 3) & ~1;
      }
    return std::nullopt;
  };
  const std::optional<int> rows = agreed(&KeyframeBars::rows);
  const std::optional<int> columns = agreed(&KeyframeBars::columns);
  if (!rows && !columns) return std::nullopt;
  return BarDepths{rows.value_or(0), columns.value_or(0)};
}
