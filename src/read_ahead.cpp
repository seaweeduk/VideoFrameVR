// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "read_ahead.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace {
// A short forward seek can leave a gap before w.next, even when it has
// reached EOF. Count only contiguous blocks, including reads in flight.
struct Gap {
  uint64_t offset, end;
  int blocks;
};
Gap lacking(const ReadAhead& r, const ReadAhead::Window& w, uint64_t length) {
  uint64_t at = w.at;
  for (int left = 2; left > 0 && at < length; --left) {
    uint64_t next = at, end = length;
    for (const auto& b : r.blocks) {
      if (b.window != w.id || b.generation != r.generation) continue;
      if (b.offset > at) end = std::min(end, b.offset);
      else if (b.offset + b.bytes.size() > at) {
        next = b.offset + b.bytes.size();
        break;
      }
    }
    if (next == at) return {at, end, left};
    at = next;
  }
  return {};
}
}  // namespace

ReadAhead::Clock::duration ReadAhead::retryPause() const {
  using namespace std::chrono_literals;
  return std::clamp<Clock::duration>((Clock::now() - *lostSince) / 8, 250ms, 2s);
}

void ReadAhead::seek(uint64_t offset) {
  position = offset;
  auto covers = [&](const Window& w) {
    if (offset >= w.at && offset <= w.next + kBlock) return true;
    return std::any_of(blocks.begin(), blocks.end(), [&](const Block& b) {
      return b.window == w.id && b.generation == generation && offset >= b.offset &&
             offset < b.offset + b.bytes.size();
    });
  };
  auto it = std::find_if(windows.begin(), windows.end(), covers);
  Window w = it != windows.end() ? *it : Window{++windowIds, offset, offset};
  if (it != windows.end()) windows.erase(it);
  else if (windows.size() == kWindows) windows.erase(windows.begin());
  w.at = offset;
  w.next = std::max(w.next, offset);
  windows.push_back(w);
}

void ReadAhead::retire() {
  blocks.remove_if([&](auto& b) {
    if (b.pending) return false;
    const auto w = std::find_if(windows.begin(), windows.end(),
                                [&](auto& x) { return x.id == b.window; });
    const bool unneeded = b.generation != generation || w == windows.end() ||
                          b.offset + b.bytes.size() + kBlock <= w->at;
    if (unneeded && b.bytes.capacity() > spare.capacity()) spare = std::move(b.bytes);
    return unneeded;
  });
}

void ReadAhead::queue(uint64_t chunk, uint64_t length) {
  for (auto w = windows.rbegin(); w != windows.rend(); ++w) {
    auto gap = lacking(*this, *w, length);
    for (; gap.blocks > 0 && gap.offset < gap.end; --gap.blocks) {
      const size_t n = std::min(chunk, gap.end - gap.offset);
      std::vector<uint8_t> bytes = std::exchange(spare, {});
      bytes.resize(n);
      blocks.push_back({this, generation, w->id, gap.offset, std::move(bytes)});
      gap.offset += n;
      w->next = std::max(w->next, gap.offset);
    }
  }
}

size_t ReadAhead::take(void* out, uint64_t count) {
  for (auto& b : blocks) if (b.generation == generation && b.done &&
      position >= b.offset && position < b.offset + b.filled) {
    const size_t at = position - b.offset, n = std::min<uint64_t>(count, b.filled - at);
    memcpy(out, b.bytes.data() + at, n);
    position += n;
    if (!windows.empty()) windows.back().at = position;
    return n;
  }
  return 0;
}

bool ReadAhead::wantsBlocks(uint64_t length) const {
  return std::any_of(windows.begin(), windows.end(),
                     [&](const Window& w) { return lacking(*this, w, length).blocks > 0; });
}
