// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "spatial_room.h"

#ifdef HAVE_STEAM_AUDIO
#include "spatial_acoustics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace {

constexpr int kBlock = 256, kRate = 48000, kOrder = 2;
constexpr float kGroundGain = .32f;  // Same pressure scale as the baked ground return.
constexpr int kBands = (kOrder + 1) * (kOrder + 1);
using Weights = std::array<float, kBands>;
using Block = std::array<float, kBlock>;

// Real orthonormal spherical harmonics in Steam Audio's ACN order. Evaluating
// once per path lets all reflections share a single binaural decoder.
Weights encode(Vec3 d) {
  const float x = -d.z, y = -d.x, z = d.y;  // forward, left, up
  return {0.282095f, 0.488603f*y, 0.488603f*z, 0.488603f*x,
          1.092548f*x*y, 1.092548f*y*z, 0.315392f*(3*z*z-1), 1.092548f*x*z,
          0.546274f*(x*x-y*y)};
}

constexpr auto ramp = [] {
  Block v{};
  for (int i = 0; i < kBlock; ++i) v[i] = i + 1;
  return v;
}();

// A rotation mixes only harmonics of the same degree. Project the rotated
// basis back onto that basis using the 14-point Lebedev rule (exact through
// degree five; the products here have degree at most four).
struct FieldRotation {
  Weights matrix[kBands]{};

  explicit FieldRotation(const Mat4& rotation) {
    static_assert(kOrder == 2);
    for (int x = -1; x <= 1; ++x)
      for (int y = -1; y <= 1; ++y)
        for (int z = -1; z <= 1; ++z) {
          const int n = x*x + y*y + z*z;
          if (n != 1 && n != 3) continue;
          const auto d = normalize(Vec3{float(x), float(y), float(z)});
          const auto source = encode(d), target = encode(transformDir(rotation, d));
          const float area = 12.566370614359f * (n == 1 ? 1.f / 15 : 3.f / 40);
          for (int l = 1; l <= kOrder; ++l) {
            const int end = (l + 1) * (l + 1);
            for (int i = l*l; i < end; ++i)
              for (int j = l*l; j < end; ++j)
                matrix[i][j] += area * target[i] * source[j];
          }
        }
  }

  void apply(const FieldRotation& from, const Block* field, Block* listener) const {
    listener[0] = field[0];  // omnidirectional
    for (int l = 1; l <= kOrder; ++l) {
      const int end = (l + 1) * (l + 1);
      for (int row = l*l; row < end; ++row) {
        listener[row].fill(0);
        for (int col = l*l; col < end; ++col) {
          const float start = from.matrix[row][col];
          const float step = (matrix[row][col] - start) / kBlock;
          for (int i = 0; i < kBlock; ++i)
            listener[row][i] += field[col][i] * (start + ramp[i] * step);
        }
      }
    }
  }
};

struct History {
  // A 100 m excess path is just under 14,000 samples at 48 kHz.
  static constexpr int kSize = 16384, kMask = kSize - 1;
  std::array<float, kSize + kBlock> full{}, low{};
  float pole = 0;
  Reflection last{};

  void write(int at, const float* samples) {
    for (int i = 0; i < kBlock; ++i) {
      full[at + i] = samples[i];
      pole += 0.23f * (samples[i] - pole);  // 2 kHz surface absorption crossover
      low[at + i] = pole;
    }
    // Mirror the first block. Even a fractional delay crossing the end
    // of the ring can then read both neighbouring samples contiguously.
    if (at == 0) {
      std::copy_n(full.begin(), kBlock, full.begin() + kSize);
      std::copy_n(low.begin(), kBlock, low.begin() + kSize);
    }
    if (std::abs(pole) < 1e-20f) pole = 0;
  }

  void read(int at, const Reflection& path, Block& block) const {
    const float delay = path.seconds * kRate;
    const int whole = static_cast<int>(delay);
    const float fraction = delay - whole;
    const int first = (at - whole - 1) & kMask;
    for (int i = 0; i < kBlock; ++i) {
      const int q = first + i, p = q + 1;
      const float bass = low[p] + fraction * (low[q] - low[p]);
      const float sample = full[p] + fraction * (full[q] - full[p]);
      block[i] = path.high * sample + (path.low - path.high) * bass;
    }
  }
};

// Image of a moving source in the tracked horizontal plane. Work in
// listener coordinates so the ground never tips with the picture.
Reflection ground(const SpatialPose& pose, int c) {
  const float distance = pose.distances[c];
  const Vec3 ray = pose.speakers[c] * distance;
  const float above = dot(ray, pose.up) + pose.height;
  if (above <= 0 || pose.height <= 0) return {};
  const Vec3 image = ray - pose.up * (2 * above);
  const float path = length(image);
  const float delay = (path - distance) / 343;
  if (delay <= 0 || delay > .29f) return {};
  // Fade at grazing incidence as the image merges with the direct sound.
  const float facing = .5f + .5f * dot(pose.speakers[c], image) / path;
  const float gain = kGroundGain * std::min(1.f, delay * 1000) * facing * distance / path;
  return {image * (1 / path), delay, gain * pose.groundLow, gain * pose.groundHigh};
}

// Lossless mixing between staggered delays builds echo density before
// feedback. The short feed-forward paths carry no repeating copies.
struct Diffuser {
  float data[4][512]{};
  int at = 0, offset[4]{};

  void apply(float* v) {
    const float a = v[0]+v[1], b = v[0]-v[1], c = v[2]+v[3], d = v[2]-v[3];
    const float mixed[] = {a+c, b+d, a-c, b-d};
    for (int j = 0; j < 4; ++j) {
      data[j][at] = mixed[j] * .5f;
      v[j] = data[j][(at - offset[j]) & 511];
    }
    at = (at+1) & 511;
  }
};

struct Tail {
  Diffuser stages[3];
  Block drive[4];
  struct Line {
    std::array<float, 1536> data{};
    float gain = 0, pole = 0, damping = 0;
    int at = 0, length = 0;
  } lines[8];
  float early = 0, lateral = 0, late = 0;

  void tune(const AcousticSeat& seat) {
    // Stagger the first scattered arrivals over 0.19–0.66 mean flights.
    // No zero-delay route: that would mix a copy into the direct sound.
    constexpr float spacing[] = {.139f, .193f, .241f, .307f, .367f, .431f, .503f, .587f};
    const float flight = seat.meanFreeTime * kRate;
    constexpr float delays[][4] = {{.041f, .092f, .168f, .224f}, {.132f, .217f, .055f, .079f},
                                   {.222f, .090f, .136f, .183f}};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 4; ++j) stages[i].offset[j] = std::clamp(int(delays[i][j]*flight), 1, 511);
    // Integrate exponential energy decay over the first mean flight.
    // Approximate early scattering as a pair of lateral arrivals: the
    // order-one side harmonic has √3 times the omnidirectional weight.
    const float loss = 13.81551f * seat.meanFreeTime / seat.decay;  // ln(10^6)
    const float remaining = std::exp(-loss);
    early = std::sqrt(1 - remaining);
    lateral = std::sqrt(3.f) * early;
    // Normalise the feedback sum at the mean line length (0.346 flights).
    // The drive enters twice with opposite signs. We take four of eight
    // outputs, so those factors cancel. The raw Hadamard still needs 1/√8.
    // Leave 3 dB of margin on the tail for dialogue with recorded ambience.
    late = std::sqrt(.5f * remaining * std::expm1(.346f * loss) / 8);
    for (int j = 0; j < 8; ++j) {
      auto& line = lines[j];
      line.length = std::clamp(int(flight * spacing[j]), 1, 1534) | 1;
      line.gain = std::pow(.001f, line.length / (seat.decay * kRate));
      // Solve for the one-pole magnitude at 4 kHz. The loss per pass
      // scales with the length of this line, just like the midband loss.
      const float high = std::pow(.001f, line.length / (seat.highDecay * kRate));
      const float k = std::max(0.f, (line.gain*line.gain/(high*high)-1) / .26794919f);
      line.damping = 2*k / (1+2*k+std::sqrt(1+4*k));
    }
  }

  void scatter(Block* field) {
    for (int i = 0; i < kBlock; ++i) {
      float input[] = {drive[0][i], drive[1][i], drive[2][i], drive[3][i]};
      for (auto& stage : stages) stage.apply(input);
      float v[8];
      for (int j = 0; j < 8; ++j) {
        auto& line = lines[j];
        const float x = line.data[line.at];
        line.pole = x + line.damping * (line.pole-x);
        v[j] = line.gain * line.pole;
      }
      for (int stride = 1; stride <= 4; stride *= 2)
        for (int base = 0; base < 8; base += 2*stride)
          for (int k = base; k < base + stride; ++k) {
            const float a = v[k], b = v[k+stride];
            v[k] = a + b;
            v[k+stride] = a - b;
          }
      for (int j = 0; j < 8; ++j) {
        auto& line = lines[j];
        const float sample = .35355339f * v[j] + (j < 4 ? input[j] : -input[j-4]);
        line.data[line.at] = std::abs(sample) < 1e-20f ? 0 : sample;
        if (++line.at == line.length) line.at = 0;
      }
      // Two differently delayed diffuser outputs carry the sum and
      // difference of the lateral pair, in room coordinates before rotation.
      field[0][i] += late * v[6] + early * input[3];
      field[1][i] += late * v[4] + lateral * input[0];
      field[2][i] += late * v[7];
      field[3][i] += late * v[5];
    }
  }
};

}  // namespace

struct SpatialRoom::State {
  IPLAmbisonicsBinauralEffect decoder = nullptr;
  IPLAmbisonicsBinauralEffectParams params{};
  const AcousticSeat* seat = nullptr;
  std::optional<FieldRotation> rotation;
  Weights weights[kSpatialSpeakers][AcousticSpeaker::kMaxPaths];
  History history[kSpatialPlanes];
  Block field[kBands], listener[kBands], wet[2];
  Tail tail;
  int at = 0;
  float level = 0;

  ~State() {
    if (decoder) iplAmbisonicsBinauralEffectRelease(&decoder);
  }

  void clear() {
    iplAmbisonicsBinauralEffectReset(decoder);
    for (auto& h : history) h = {};
    tail = {};
    seat = nullptr;
    rotation.reset();
    level = 0;
    at = 0;
  }

  void enter(const SpatialPose& pose) {
    seat = pose.seat;
    // Movable screens have one live image in listener coordinates.
    if (!seat->id[0]) return;
    if (seat->decay) tail.tune(*seat);
    rotation.emplace(pose.roomToHead);
    for (int c = 0; c < kSpatialSpeakers; ++c) {
      const auto& source = seat->speakers[c];
      for (int j = 0; j < source.count; ++j) weights[c][j] = encode(source.paths[j].arrival);
    }
  }

  void mixPaths(const History& h, const AcousticSpeaker& source, const Weights* w) {
    Block block[4];
    int path = 0;
    for (; path + 4 <= source.count; path += 4) {
      for (int j = 0; j < 4; ++j) h.read(at, source.paths[path+j], block[j]);
      for (int b = 0; b < kBands; ++b)
        for (int i = 0; i < kBlock; ++i)
          field[b][i] += block[0][i] * w[path][b] + block[1][i] * w[path+1][b] +
                         block[2][i] * w[path+2][b] + block[3][i] * w[path+3][b];
    }
    for (; path < source.count; ++path) {
      h.read(at, source.paths[path], block[0]);
      for (int b = 0; b < kBands; ++b)
        for (int i = 0; i < kBlock; ++i) field[b][i] += block[0][i] * w[path][b];
    }
  }

  void reflect(int plane, SpatialChannel speaker, const float* samples, const SpatialPose& pose) {
    auto& h = history[plane];
    h.write(at, samples);
    const int c = static_cast<int>(speaker);
    const auto& source = seat->speakers[c];
    if (rotation) {
      // Different lines for left and right keep centre-panned speech
      // from building up coherently, even at symmetrical seats.
      if (source.diffuse) {
        const float send = .56418958f * source.diffuse;  // norm of order-one basis
        for (int i = 0; i < kBlock; ++i) tail.drive[c % 4][i] += send * samples[i];
      }
      return mixPaths(h, source, weights[c]);
    }
    const Reflection p = ground(pose, c);
    if (!level) h.last = p;
    if (!p.low && !h.last.low) return;
    Block block;
    h.read(at, p, block);
    if (p.seconds != h.last.seconds || p.low != h.last.low) {
      Block old;
      h.read(at, h.last, old);
      for (int i = 0; i < kBlock; ++i)
        block[i] = old[i] + (block[i] - old[i]) * (ramp[i] / kBlock);
    }
    const auto from = encode(h.last.arrival), to = encode(p.arrival);
    h.last = p;
    for (int b = 0; b < kBands; ++b) {
      const float step = (to[b] - from[b]) / kBlock;
      for (int i = 0; i < kBlock; ++i)
        field[b][i] += block[i] * (from[b] + ramp[i] * step);
    }
  }

  void decode(const Mat4& toHead) {
    if (rotation) {
      if (seat->decay) tail.scatter(field);
      const FieldRotation next(toHead);
      next.apply(*rotation, field, listener);
      rotation = next;
    }
    float* planes[kBands];
    for (int i = 0; i < kBands; ++i) planes[i] = (rotation ? listener : field)[i].data();
    float* stereo[] = {wet[0].data(), wet[1].data()};
    IPLAudioBuffer in{kBands, kBlock, planes}, out{2, kBlock, stereo};
    iplAmbisonicsBinauralEffectApply(decoder, &params, &in, &out);
  }
};

SpatialRoom::SpatialRoom() = default;
SpatialRoom::~SpatialRoom() = default;

bool SpatialRoom::prepare(int sampleRate, int blockSize, IPLContext context, IPLHRTF hrtf) {
  if (sampleRate != kRate || blockSize != kBlock) return false;
  state_ = std::make_unique<State>();
  IPLAudioSettings audio{kRate, kBlock};
  IPLAmbisonicsBinauralEffectSettings settings{hrtf, kOrder};
  state_->params = {hrtf, kOrder};
  return iplAmbisonicsBinauralEffectCreate(context, &audio, &settings, &state_->decoder) == IPL_STATUS_SUCCESS;
}

void SpatialRoom::reset() {
  if (state_) state_->clear();
}

void SpatialRoom::process(const SpatialPose& pose, const float* const* inputs,
                          const SpatialChannel* layout, int channels, float* left, float* right) {
  auto& s = *state_;
  if (!s.seat) {
    if (!pose.seat || pose.roomEffect == 0) return;
    s.enter(pose);
  }
  for (auto& channel : s.field) channel.fill(0);
  if (s.seat->decay) for (auto& channel : s.tail.drive) channel.fill(0);
  for (int c = 0; c < channels; ++c)
    if (layout[c] != SpatialChannel::Lfe)
      s.reflect(c, layout[c], inputs[c], pose);
  s.decode(pose.roomToHead);
  s.at = (s.at + kBlock) & History::kMask;
  // Fade out the old room before dropping its history on a change of seat.
  const float target = s.seat == pose.seat ? pose.roomEffect : 0;
  for (int i = 0; i < kBlock; ++i) {
    const float gain = s.level + (target - s.level) * ((i + 1.0f) / kBlock);
    left[i] += s.wet[0][i] * gain;
    right[i] += s.wet[1][i] * gain;
  }
  s.level = target;
  if (target == 0) s.clear();
}
#endif
