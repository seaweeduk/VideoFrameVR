// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "spatial_output.h"

#include "platform.h"
#include "spatial_renderer.h"

#include <cstdio>
#include <system_error>

// Optional private libmpv ABI (mpv-spatial.patch). Registration belongs to
// this handle, not to an option or a filter string a playlist could supply.
extern "C" int mpv_set_spatial_audio_v2(
    mpv_handle*, void*, int headset, int (*)(void*, const unsigned char*, int),
    int (*)(void*, const float* const*, const unsigned char*, int, float*, float*, int))
    __attribute__((weak));

namespace {

// mp_speaker_id uses WAVEFORMATEXTENSIBLE bit positions, not plane indices.
// If any speaker is unknown, leave the entire layout to mpv's normal mixer.
bool mapSpeakers(const unsigned char* speakers, int channels, SpatialChannel* layout) {
  if (channels < 1 || channels > kSpatialPlanes) return false;
  unsigned used = 0;
  for (int i = 0; i < channels; ++i) {
    switch (speakers[i]) {
      case 0: layout[i] = SpatialChannel::Left; break;
      case 1: layout[i] = SpatialChannel::Right; break;
      case 2: layout[i] = SpatialChannel::Center; break;
      case 3: layout[i] = SpatialChannel::Lfe; break;
      case 4: layout[i] = SpatialChannel::BackLeft; break;
      case 5: layout[i] = SpatialChannel::BackRight; break;
      case 6: layout[i] = SpatialChannel::InnerLeft; break;
      case 7: layout[i] = SpatialChannel::InnerRight; break;
      case 8: layout[i] = SpatialChannel::BackCenter; break;
      case 33:  // surround direct
      case 9: layout[i] = SpatialChannel::SideLeft; break;
      case 34:
      case 10: layout[i] = SpatialChannel::SideRight; break;
      case 11: layout[i] = SpatialChannel::Top; break;
      case 12: layout[i] = SpatialChannel::TopFrontLeft; break;
      case 13: layout[i] = SpatialChannel::TopFrontCenter; break;
      case 14: layout[i] = SpatialChannel::TopFrontRight; break;
      case 15: layout[i] = SpatialChannel::TopBackLeft; break;
      case 16: layout[i] = SpatialChannel::TopBackCenter; break;
      case 17: layout[i] = SpatialChannel::TopBackRight; break;
      case 31: layout[i] = SpatialChannel::WideLeft; break;
      case 32: layout[i] = SpatialChannel::WideRight; break;
      case 36: layout[i] = SpatialChannel::TopSideLeft; break;
      case 37: layout[i] = SpatialChannel::TopSideRight; break;
      default: return false;
    }
    const unsigned bit = 1u << static_cast<int>(layout[i]);
    if (used & bit) return false;
    used |= bit;
  }
  // Both side and back labels occur in 5.1 files. A single surround
  // pair feeds the side and rear cabinets together in a cinema.
  using Ch = SpatialChannel;
  const auto pair = [](Ch left, Ch right) {
    return (1u << static_cast<int>(left)) | (1u << static_cast<int>(right));
  };
  const unsigned side = pair(Ch::SideLeft, Ch::SideRight);
  const unsigned back = pair(Ch::BackLeft, Ch::BackRight);
  const unsigned surrounds = used & (side | back | (1u << static_cast<int>(Ch::BackCenter)));
  if (surrounds == side || surrounds == back) {
    for (int i = 0; i < channels; ++i) {
      if (layout[i] == Ch::SideLeft || layout[i] == Ch::BackLeft) layout[i] = Ch::SurroundLeft;
      if (layout[i] == Ch::SideRight || layout[i] == Ch::BackRight) layout[i] = Ch::SurroundRight;
    }
  }
  return true;
}

}  // namespace

SpatialOutput::SpatialOutput() = default;

SpatialOutput::~SpatialOutput() {
  if (worker_.joinable()) worker_.join();
}

void SpatialOutput::attach(mpv_handle* mpv) {
#ifdef HAVE_STEAM_AUDIO
  if (mpv_set_spatial_audio_v2 &&
      mpv_set_spatial_audio_v2(mpv, this, kStandaloneHeadset, accept, render))
    state_ = State::Idle;
#else
  (void)mpv;
#endif
}

void SpatialOutput::setEnabled(bool enabled) {
  if (!available() || enabled_.load() == enabled) return;
  enabled_ = enabled;
  if (!enabled || state_ != State::Idle) return;
  state_ = State::Preparing;
  try {
    worker_ = std::thread(&SpatialOutput::prepare, this);
  } catch (const std::system_error&) {
    state_ = State::Unavailable;
    std::fprintf(stderr, "Could not start spatial audio setup\n");
  }
}

void SpatialOutput::prepare() {
  try {
    auto renderer = std::make_unique<SpatialRenderer>(scene_);
    if (renderer->prepare(48000, 256)) {
      renderer_ = std::move(renderer);
      state_ = State::Ready;  // publishes the renderer to accept()
      return;
    }
  } catch (const std::exception&) {
    // Allocation or initialization failed. Keep playing through mpv.
  }
  state_ = State::Unavailable;
  std::fprintf(stderr, "Could not prepare spatial audio\n");
}

int SpatialOutput::accept(void* ctx, const unsigned char* speakers, int channels) {
  auto& output = *static_cast<SpatialOutput*>(ctx);
  if (!output.enabled_) return 0;
  const State state = output.state_;
  if (state != State::Ready && state != State::Active && state != State::UnsupportedTrack) return 0;
  SpatialChannel layout[kSpatialPlanes];
  const bool supported = mapSpeakers(speakers, channels, layout);
  const State next = supported ? State::Active : State::UnsupportedTrack;
  if (state != next) output.state_ = next;
  return supported;
}

int SpatialOutput::render(void* ctx, const float* const* planes, const unsigned char* speakers,
                          int channels, float* left, float* right, int reset) {
  // mpv drains accepted frames even after a toggle. The renderer lives
  // through that drain; the first block after a seek or re-enable resets it.
  auto& renderer = *static_cast<SpatialOutput*>(ctx)->renderer_;
  SpatialChannel layout[kSpatialPlanes];
  if (!mapSpeakers(speakers, channels, layout)) return 0;
  if (reset) renderer.reset();
  renderer.process(planes, layout, channels, left, right);
  return 1;
}
