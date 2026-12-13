#include "spatial_renderer.h"

#include <algorithm>

#ifdef HAVE_STEAM_AUDIO
#include "spatial_room.h"
#include "spatial_scene.h"

#include <phonon.h>

#include <cmath>
#include <utility>
#endif

namespace {

constexpr int kFrames = 256;

#ifdef HAVE_STEAM_AUDIO
constexpr int kRate = 48000;
constexpr float kSplitGain = 0.70710678f;  // -3 dB

struct Binaural {
  IPLContext context = nullptr;
  IPLHRTF hrtf = nullptr;
  IPLBinauralEffect effects[kSpatialPlanes]{};
  Vec3 directions[kSpatialPlanes]{};
  float ears[2][kFrames]{};

  ~Binaural() {
    for (auto& effect : effects) {
      if (effect) iplBinauralEffectRelease(&effect);
    }
    if (hrtf) iplHRTFRelease(&hrtf);
    if (context) iplContextRelease(&context);
  }

  bool prepare() {
    IPLContextSettings settings{};
    settings.version = STEAMAUDIO_VERSION;
#if defined(__aarch64__)
    settings.simdLevel = IPL_SIMDLEVEL_NEON;
#else
    settings.simdLevel = IPL_SIMDLEVEL_AVX2;
#endif
    if (iplContextCreate(&settings, &context) != IPL_STATUS_SUCCESS) return false;

    IPLAudioSettings audio{kRate, kFrames};
    IPLHRTFSettings head{};
    head.type = IPL_HRTFTYPE_DEFAULT;
    head.volume = 1.0f;
    head.normType = IPL_HRTFNORMTYPE_RMS;
    if (iplHRTFCreate(context, &audio, &head, &hrtf) != IPL_STATUS_SUCCESS) return false;

    // One convolution tail per input plane. mpv resets these on a layout change.
    IPLBinauralEffectSettings speaker{hrtf};
    for (int i = 0; i < kSpatialPlanes; ++i) {
      if (iplBinauralEffectCreate(context, &audio, &speaker, &effects[i]) != IPL_STATUS_SUCCESS)
        return false;
    }
    return true;
  }

  void reset() {
    for (auto effect : effects) {
      if (effect) iplBinauralEffectReset(effect);
    }
    for (Vec3& d : directions) d = {};
  }

  void add(int index, Vec3 target, float* samples, float* left, float* right) {
    // Smooth pose steps in listener space, including turns across the rear seam.
    // The first valid pose takes effect immediately. Steam Audio crossfades the
    // impulse responses within its overlap window.
    Vec3& d = directions[index];
    if (dot(target, target) > 0.0f) d = normalize(d * 0.4f + target * 0.6f);
    IPLBinauralEffectParams params{};
    params.direction = dot(d, d) > 0.0f ? IPLVector3{d.x, d.y, d.z} : IPLVector3{0, 0, -1};
    params.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
    params.spatialBlend = 1.0f;
    params.hrtf = hrtf;
    float* planes[]{ears[0], ears[1]};
    IPLAudioBuffer in{1, kFrames, &samples};
    IPLAudioBuffer out{2, kFrames, planes};
    iplBinauralEffectApply(effects[index], &params, &in, &out);
    for (int i = 0; i < kFrames; ++i) {
      left[i] += ears[0][i];
      right[i] += ears[1][i];
    }
  }
};

// The subwoofer is not a point source. A 120 Hz Butterworth low-pass also
// delays the bass by roughly the same 2 ms as the direct binaural path.
struct Subwoofer {
  double z1 = 0, z2 = 0;

  void add(const float* samples, float* left, float* right) {
    const double g = std::tan(3.141592653589793 * 120 / kRate);
    const double scale = 1 / (1 + std::sqrt(2.0) * g + g * g);
    const double b = g * g * scale;
    const double a1 = 2 * (g * g - 1) * scale;
    const double a2 = (1 - std::sqrt(2.0) * g + g * g) * scale;
    for (int i = 0; i < kFrames; ++i) {
      const double x = b * samples[i];
      const double y = x + z1;
      z1 = 2 * x - a1 * y + z2;
      z2 = x - a2 * y;
      const float bass = kSplitGain * static_cast<float>(y);
      left[i] += bass;
      right[i] += bass;
    }
    if (std::abs(z1) + std::abs(z2) < 1e-24) z1 = z2 = 0;
  }
};

// Keep the level change ahead of both the direct speaker and its reflections.
// A centre-only mono track would just get louder, with no change in balance.
struct SpeakerLevel {
  int db = 0;
  // A reset can cut into a sustained note. Fade the first block in before
  // convolution so the delayed HRTF peak doesn't start with a hard edge.
  float gain = 0;

  static int level(SpatialChannel speaker, int channels, const SpatialPose& pose) {
    using Ch = SpatialChannel;
    switch (speaker) {
      case Ch::Center: return channels > 1 ? pose.dialogueDb : 0;
      case Ch::Lfe: return pose.lfeDb;
      case Ch::SideLeft: case Ch::SideRight:
      case Ch::BackLeft: case Ch::BackCenter: case Ch::BackRight: return pose.surroundDb;
      default: return 0;
    }
  }

  void copy(const float* input, float* out, int target) {
    if (gain == 1 && target == 0) {
      for (int i = 0; i < kFrames; ++i) out[i] = std::isfinite(input[i]) ? input[i] : 0;
      return;
    }
    const float start = gain;
    if (!start || target != db) {
      db = target;
      gain = std::pow(10.f, db / 20.f);
    }
    const float step = (gain - start) / kFrames;
    for (int i = 0; i < kFrames; ++i) {
      const float sample = std::isfinite(input[i]) ? input[i] : 0;
      out[i] = sample * (start + (i + 1) * step);
    }
  }
};

// Hold back 64 samples (1.33 ms) so even a transient at the start of the
// next block gets a full gain ramp. Link the ears to preserve level cues.
struct StereoMix {
  static constexpr int kRamp = 64;
  static constexpr float kCeiling = 0.89f;  // -1 dBFS
  static constexpr float kRelease = 0.01325f;  // 1 - exp(-64 / (48000 * 0.1)), 100 ms
  float left[kFrames + kRamp]{};
  float right[kFrames + kRamp]{};
  float gain = 1;

  float peak(int start) const {
    float level = 0;
    for (int i = start; i < start + kRamp; ++i)
      level = std::max(level, std::max(std::abs(left[i]), std::abs(right[i])));
    return level;
  }

  void finish(int channels, bool reduceLoud, float* outLeft, float* outRight) {
    // Each ear hears both stereo speakers. Keep the same reference level
    // for surround rather than turning dialogue down with each extra channel.
    const float trim = channels == 1 ? 1.0f : kSplitGain;
    // Compress 2:1 above -18 dBFS, with a slower 300 ms recovery so that
    // quieter sounds between successive peaks don't pump. Use the limiter's
    // existing lookahead and one gain for both ears, without makeup gain.
    const float release = reduceLoud ? 0.004435f : kRelease;
    constexpr float threshold = 0.12589254f;
    float current = peak(0);
    for (int start = 0; start < kFrames; start += kRamp) {
      const float next = peak(start + kRamp);
      // Both ends of the ramp must be safe for this span.
      const float level = std::max(current, next);
      float ceiling = level * trim > kCeiling ? kCeiling / level : trim;
      if (reduceLoud && level * trim > threshold)
        ceiling = std::min(ceiling, std::sqrt(threshold * trim / level));
      const float end = std::min(ceiling, gain + (trim - gain) * release);
      for (int j = 0; j < kRamp; ++j) {
        const int i = start + j;
        const float g = gain + (end - gain) * ((j + 1.0f) / kRamp);
        outLeft[i] = left[i] * g;
        outRight[i] = right[i] * g;
      }
      gain = end;
      current = next;
    }
    std::copy_n(left + kFrames, kRamp, left);
    std::copy_n(right + kFrames, kRamp, right);
  }
};
#endif

}  // namespace

#ifdef HAVE_STEAM_AUDIO
struct SpatialRenderer::State {
  Binaural direct;
  SpatialRoom room;  // Borrows direct's context and HRTF, so must be destroyed first.
  SpatialPose pose{};
  Subwoofer sub;
  SpeakerLevel levels[kSpatialPlanes];
  StereoMix mix;
  float samples[kSpatialPlanes][kFrames]{};
};

bool SpatialRenderer::prepare(int sampleRate, int blockSize) {
  state_.reset();
  if (sampleRate != kRate || blockSize != kFrames) return false;
  auto state = std::make_unique<State>();
  if (!state->direct.prepare()) return false;
  if (!state->room.prepare(sampleRate, blockSize, state->direct.context, state->direct.hrtf))
    return false;
  state_ = std::move(state);
  return true;
}

void SpatialRenderer::reset() {
  if (!state_) return;
  state_->direct.reset();
  state_->room.reset();
  state_->sub = {};
  for (auto& level : state_->levels) level = {};
  state_->mix = {};
}

void SpatialRenderer::process(const float* const* inputs, const SpatialChannel* layout, int channels,
                              float* left, float* right) {
  if (!state_ || channels <= 0 || channels > kSpatialPlanes) {
    std::fill_n(left, kFrames, 0.0f);
    std::fill_n(right, kFrames, 0.0f);
    return;
  }
  auto& s = *state_;
  scene_.read(s.pose);
  float* mixLeft = s.mix.left + StereoMix::kRamp;
  float* mixRight = s.mix.right + StereoMix::kRamp;
  std::fill_n(mixLeft, kFrames, 0.0f);
  std::fill_n(mixRight, kFrames, 0.0f);
  float* planes[kSpatialPlanes];
  for (int c = 0; c < channels; ++c) {
    // Steam Audio expects mutable planes. Keep non-finite samples out of
    // both the convolution history and the room's feedback paths.
    planes[c] = s.samples[c];
    s.levels[c].copy(inputs[c], planes[c], SpeakerLevel::level(layout[c], channels, s.pose));
    if (layout[c] == SpatialChannel::Lfe) {
      s.sub.add(planes[c], mixLeft, mixRight);
    } else {
      const int index = static_cast<int>(layout[c]);
      s.direct.add(c, s.pose.speakers[index], planes[c], mixLeft, mixRight);
    }
  }
  s.room.process(s.pose, planes, layout, channels, mixLeft, mixRight);
  s.mix.finish(channels, s.pose.reduceLoud, left, right);
}
#else
struct SpatialRenderer::State {};

bool SpatialRenderer::prepare(int, int) {
  (void)scene_;
  return false;
}

void SpatialRenderer::reset() {}

void SpatialRenderer::process(const float* const*, const SpatialChannel*, int, float* left,
                              float* right) {
  std::fill_n(left, kFrames, 0.0f);
  std::fill_n(right, kFrames, 0.0f);
}
#endif

SpatialRenderer::SpatialRenderer(SpatialScene& scene) : scene_(scene) {}
SpatialRenderer::~SpatialRenderer() = default;
