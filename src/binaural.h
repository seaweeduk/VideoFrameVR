// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <phonon.h>

// One convolution tail and smoothed direction per independently moving source.
template <int sources>
struct BinauralBank {
  static constexpr int kFrames = 256;
  static constexpr int kRate = 48000;
  IPLContext context = nullptr;
  IPLHRTF hrtf = nullptr;
  IPLBinauralEffect effects[sources]{};
  Vec3 directions[sources]{};
  Vec3 heard[sources]{};  // the direction each effect's filter is for
  float ears[2][kFrames]{};

  BinauralBank() = default;
  BinauralBank(const BinauralBank&) = delete;
  BinauralBank& operator=(const BinauralBank&) = delete;
  ~BinauralBank() {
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

    IPLBinauralEffectSettings speaker{hrtf};
    for (auto& effect : effects) {
      if (iplBinauralEffectCreate(context, &audio, &speaker, &effect) != IPL_STATUS_SUCCESS)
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
    // Follows in steps too small to hear.
    constexpr float kStep = 0.1f * 3.14159265f / 180;
    Vec3& h = heard[index];
    if (dot(d - h, d - h) > kStep * kStep) h = d;
    IPLBinauralEffectParams params{};
    params.direction = dot(h, h) > 0.0f ? IPLVector3{h.x, h.y, h.z} : IPLVector3{0, 0, -1};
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
