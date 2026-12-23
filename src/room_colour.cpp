// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "room_colour.h"

#include <algorithm>
#include <cmath>

// SteamVR's own steps, in its order of operations, so that its picks come
// out the same to the last bit where they can.
namespace {

constexpr int kQuarter = RoomColour::kSize / 2;
// How long a quarter's colour takes to get half way to its pick (seconds):
// the shortest when the last winner lost clearly, the longest when it won.
constexpr float kFastest = 0.05f, kSlowest = 1.0f;
// How much a hue more than a bin away from the last winner must beat it by.
constexpr float kSwitchMargin = 1.2f;

// HSL's hue to one channel.
float hueChannel(float p, float q, float t) {
  if (t < 0.0f) t += 1.0f;
  else if (t > 1.0f) t -= 1.0f;
  if (t < 0.16666667f) return std::fma(t, (q - p) * 6.0f, p);
  if (t < 0.5f) return q;
  if (t < 0.6666667f) return std::fma(0.6666667f - t, (q - p) * 6.0f, p);
  return p;
}

// One texel's vote for its hue's bin, weighted by how colourful it is.
void vote(unsigned r, unsigned g, unsigned b, float* votes, float* saturation) {
  const unsigned high = std::max({r, g, b}), low = std::min({r, g, b});
  if (high == low) return;  // grey: no hue
  const unsigned sum = high + low;
  const float chroma = static_cast<float>(static_cast<int>(high - low));
  const float total = static_cast<float>(sum);
  const float s = sum < 256 ? chroma / total : chroma / static_cast<float>(static_cast<int>(510 - sum));
  const float inverse = 1.0f / chroma;
  float h = r == high   ? static_cast<float>(static_cast<int>(g - b)) * inverse
            : g == high ? static_cast<float>(static_cast<int>(b - r)) * inverse + 2.0f
                        : static_cast<float>(static_cast<int>(r - g)) * inverse + 4.0f;
  h *= 0.16666667f;
  const float hue = h >= 0.0f ? h : h + 1.0f;
  const float lightness = total * 0.0019607844f;
  const float colourful = s <= 0.0f ? 0.0f : s >= 0.2f ? 1.0f : s * 5.0f;
  if (total >= 509.99997f || lightness <= 0.0f) return;
  const float weight = total < 101.99999f    ? colourful * lightness * 5.0f
                       : total <= 407.99997f ? colourful
                                             : colourful * (1.0f - lightness) * 5.0000005f;
  if (!(weight > 0.0f)) return;
  const int bin = std::clamp(static_cast<int>(hue * 32.0f), 0, 31);
  votes[bin] += weight;
  saturation[bin] += weight * s;
}

}  // namespace

void RoomColour::analyse(const uint8_t* pixels, size_t stride, bool bgr) {
  const int red = bgr ? 2 : 0, blue = bgr ? 0 : 2;
  for (int q = 0; q < 4; ++q) {
    float votes[kBins] = {}, saturation[kBins] = {};
    const int x0 = (q & 1) * kQuarter, y0 = (q >> 1) * kQuarter;
    for (int y = y0; y < y0 + kQuarter; ++y) {
      const uint8_t* texel = pixels + y * stride + x0 * 4;
      for (int x = 0; x < kQuarter; ++x, texel += 4) vote(texel[red], texel[1], texel[blue], votes, saturation);
    }
    pick(picks_[q], votes, saturation);
  }
}

void RoomColour::pick(Pick& p, const float* votes, const float* saturation) {
  float all = 0;
  for (int i = 0; i < kBins; ++i) all += votes[i];
  // No colourful pixels: the last pick stands, and so does its ratio.
  p.voted = all > 0.0f;
  if (!p.voted) return;
  // Each bin's score with its neighbours; the first highest wins...
  float score[kBins];
  for (int i = 0; i < kBins; ++i)
    score[i] = votes[(i + 1) & (kBins - 1)] + votes[i] + votes[(i + kBins - 1) & (kBins - 1)];
  int winner = 0;
  for (int i = 1; i < kBins; ++i)
    if (score[i] > score[winner]) winner = i;
  float winning = score[winner];
  // ... unless it is more than a bin from the last winner and doesn't beat
  // it by the margin.
  p.ratio = 0.0f;
  if (p.winner >= 0) {
    const float last = score[p.winner];
    const int apart = std::abs(p.winner - winner);
    const int distance = std::min(apart, kBins - apart);
    if (distance > 1 && !(last * kSwitchMargin < winning)) {
      winner = p.winner;
      winning = last;
    }
    p.ratio = last / winning;
  }
  p.winner = winner;
  // The neighbourhood's hue, its bins' centres averaged as directions, and
  // its saturation; at half lightness.
  float x = 0, y = 0, s = 0;
  for (int k = winner - 1; k <= winner + 1; ++k) {
    const int bin = k & (kBins - 1);
    const float angle = (static_cast<float>(bin) + 0.5f) * 0.19634955f;
    x += std::cos(angle) * votes[bin];
    y += std::sin(angle) * votes[bin];
    s += saturation[bin];
  }
  float hue;
  if (x == 0.0f && y == 0.0f) {
    hue = (static_cast<float>(winner) + 0.5f) * 0.03125f;
  } else {
    const float a = std::atan2(y, x);
    hue = (a >= 0.0f ? a : a + 6.2831855f) * 0.15915494f;
  }
  const float sat = s / winning;
  if (sat <= 0.0f) {
    p.rgb[0] = p.rgb[1] = p.rgb[2] = 0.5f;
  } else {
    const float q = (sat + 0.5f) - sat * 0.5f;
    const float low = (sat * 0.5f + 1.0f) - (sat + 0.5f);
    p.rgb[0] = hueChannel(low, q, hue + 0.33333334f);
    p.rgb[1] = hueChannel(low, q, hue);
    p.rgb[2] = hueChannel(low, q, hue - 0.33333334f);
  }
  p.valid = true;
}

void RoomColour::step(double now) {
  for (const Pick& p : picks_)
    if (!p.valid) return;
  for (int q = 0; q < 4; ++q) {
    Pick& p = picks_[q];
    Filter& f = filters_[q];
    if (!f.seeded) {
      std::copy(p.rgb, p.rgb + 3, f.rgb);
      f.seeded = true;
      f.at = now;
      continue;
    }
    const double last = f.at;
    f.at = now;
    if (!(now - last > 0.0)) continue;
    const float halfLife = kFastest + std::min(std::max(p.ratio, 0.0f), 1.0f) * (kSlowest - kFastest);
    const float k = 1.0f - std::exp2(static_cast<float>(last - now) / halfLife);
    for (int c = 0; c < 3; ++c) f.rgb[c] += (p.rgb[c] - f.rgb[c]) * k;
    // SteamVR picks again from the same image every frame, which keeps the
    // winner: a ratio of 1 from then on.
    if (p.voted) p.ratio = 1.0f;
  }
}

bool RoomColour::valid() const {
  for (const Filter& f : filters_)
    if (!f.seeded) return false;
  return true;
}
