#include "spatial_room.h"

#ifdef HAVE_STEAM_AUDIO
#include "spatial_acoustics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace {

constexpr int kBlock = 256, kRate = 48000, kOrder = 3;
constexpr int kBands = (kOrder + 1) * (kOrder + 1);
using Weights = std::array<float, kBands>;
using Block = std::array<float, kBlock>;

// Real orthonormal spherical harmonics in Steam Audio's ACN order. Evaluating
// once per path lets all reflections share a single binaural decoder.
Weights encode(Vec3 d) {
  const float x = -d.z, y = -d.x, z = d.y;  // forward, left, up
  return {0.282095f, 0.488603f*y, 0.488603f*z, 0.488603f*x,
          1.092548f*x*y, 1.092548f*y*z, 0.315392f*(3*z*z-1), 1.092548f*x*z,
          0.546274f*(x*x-y*y), 0.590044f*y*(3*x*x-y*y), 2.890611f*x*y*z,
          0.457046f*y*(5*z*z-1), 0.373176f*z*(5*z*z-3), 0.457046f*x*(5*z*z-1),
          1.445306f*z*(x*x-y*y), 0.590044f*x*(x*x-3*y*y)};
}

constexpr auto ramp = [] {
  Block v{};
  for (int i = 0; i < kBlock; ++i) v[i] = i + 1;
  return v;
}();

// A rotation mixes only harmonics of the same degree. Project the rotated
// basis back onto that basis using the 26-point Lebedev rule (exact through
// degree seven; the products here have degree at most six).
struct FieldRotation {
  Weights matrix[kBands]{};

  explicit FieldRotation(const Mat4& rotation) {
    static_assert(kOrder == 3);
    constexpr float weights[] = {0, 1.f / 21, 4.f / 105, 9.f / 280};
    for (int x = -1; x <= 1; ++x)
      for (int y = -1; y <= 1; ++y)
        for (int z = -1; z <= 1; ++z) {
          const int n = x*x + y*y + z*z;
          if (!n) continue;
          const auto d = normalize(Vec3{float(x), float(y), float(z)});
          const auto source = encode(d), target = encode(transformDir(rotation, d));
          const float area = 12.566370614359f * weights[n];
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

// Diffuse late field. A lossless Householder reflection mixes the delay
// lines, each with its own loss for the room's 60 dB decay time.
struct Tail {
  static constexpr int lengths[] = {1499, 1601, 1789, 1973, 2131, 2339, 2551, 2791};
  struct Line {
    std::array<float, 2791> data{};
    float gain = 0, pole = 0;
    int at = 0;
  } lines[8];

  void tune(float decay) {
    for (int j = 0; j < 8; ++j)
      lines[j].gain = decay > 0 ? std::pow(0.001f, lengths[j] / (decay * kRate)) : 0;
  }

  void add(const Block& drive, float damping, Block& left, Block& right) {
    for (int i = 0; i < kBlock; ++i) {
      float sum = 0, l = 0, r = 0;
      for (int j = 0; j < 8; ++j) {
        auto& line = lines[j];
        const float x = line.data[line.at];
        line.pole = (1 - damping) * x + damping * line.pole;
        sum += line.pole;
        l += j & 1 ? x : -x;
        r += j & 2 ? x : -x;
      }
      for (int j = 0; j < 8; ++j) {
        auto& line = lines[j];
        const float sample = drive[i] + line.gain * (line.pole - 0.25f * sum);
        line.data[line.at] = std::abs(sample) < 1e-20f ? 0 : sample;
        if (++line.at == lengths[j]) line.at = 0;
      }
      left[i] += 0.025f * l;
      right[i] += 0.025f * r;
    }
  }
};

}  // namespace

struct SpatialRoom::State {
  IPLAmbisonicsBinauralEffect decoder = nullptr;
  IPLAmbisonicsBinauralEffectParams params{};
  const AcousticSeat* seat = nullptr;
  Mat4 lastRotation;
  std::optional<FieldRotation> rotation;
  Weights weights[kSpatialSpeakers][AcousticSpeaker::kMaxPaths];
  History history[kSpatialPlanes];
  Block field[kBands], listener[kBands], drive, wet[2];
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
    tail.tune(seat->decay);
    lastRotation = pose.roomToHead;
    // For open-air venues there is only a ground bounce. Turning each
    // arrival directly costs less there than rotating the entire field.
    if (seat->speakers[0].count < 4) return;
    rotation.emplace(lastRotation);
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

  void reflect(int plane, SpatialChannel speaker, const float* samples, const Mat4& toHead) {
    auto& h = history[plane];
    h.write(at, samples);
    const int c = static_cast<int>(speaker);
    const auto& source = seat->speakers[c];
    if (seat->decay > 0)
      for (int i = 0; i < kBlock; ++i) drive[i] += samples[i];
    if (rotation) return mixPaths(h, source, weights[c]);
    Block block;
    for (int path = 0; path < source.count; ++path) {
      const auto& p = source.paths[path];
      h.read(at, p, block);
      const auto from = encode(transformDir(lastRotation, p.arrival));
      const auto to = encode(transformDir(toHead, p.arrival));
      Weights steps;
      for (int band = 0; band < kBands; ++band)
        steps[band] = (to[band] - from[band]) / kBlock;
      // Reuse the same sample and ramp across four bands at a time.
      static_assert(kBands % 4 == 0);
      for (int band = 0; band < kBands; band += 4) {
        for (int i = 0; i < kBlock; ++i) {
          for (int j = band; j < band + 4; ++j)
            field[j][i] += block[i] * (from[j] + ramp[i] * steps[j]);
        }
      }
    }
  }

  void decode(const Mat4& toHead) {
    if (rotation) {
      const FieldRotation next(toHead);
      next.apply(*rotation, field, listener);
      rotation = next;
    }
    float* planes[kBands];
    for (int i = 0; i < kBands; ++i) planes[i] = (rotation ? listener : field)[i].data();
    float* stereo[] = {wet[0].data(), wet[1].data()};
    IPLAudioBuffer in{kBands, kBlock, planes}, out{2, kBlock, stereo};
    iplAmbisonicsBinauralEffectApply(decoder, &params, &in, &out);
    if (seat->decay > 0) tail.add(drive, seat->damping, wet[0], wet[1]);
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
  s.drive.fill(0);
  for (int c = 0; c < channels; ++c)
    if (layout[c] != SpatialChannel::Lfe)
      s.reflect(c, layout[c], inputs[c], pose.roomToHead);
  s.decode(pose.roomToHead);
  s.lastRotation = pose.roomToHead;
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
