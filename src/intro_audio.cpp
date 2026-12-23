// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "intro_audio.h"

#ifdef INTRO_SCORE
#include "binaural.h"

#include <opus/opus.h>
#include <pulse/pulseaudio.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <system_error>

extern "C" const unsigned char welcomeScore[];
extern "C" const uint32_t welcomeScoreSize;
asm(".pushsection .rodata\n"
    ".balign 4\n"
    ".global welcomeScoreSize, welcomeScore\n"
    ".hidden welcomeScoreSize, welcomeScore\n"
    "welcomeScoreSize: .long 1f - welcomeScore\n"
    "welcomeScore: .incbin \"" INTRO_SCORE "\"\n"
    "1: .popsection\n");

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kVoices = 31;
using Bank = BinauralBank<kVoices>;
constexpr int kFrames = Bank::kFrames;
constexpr double kRate = Bank::kRate;
constexpr double kDuration = 8.2;
constexpr int kBlocks = (int(kDuration * kRate) + kFrames - 1) / kFrames;
constexpr int kPacket = 960;

// The built-in score contains a mono track per placed source, then a stereo
// track for the rest. Decode sequentially, retaining only one packet each.
struct Track {
  enum Flag { Fixed = 2, Near = 4 };
  struct Header {
    uint16_t first, count, preSkip, flags;
    uint32_t bytes;
  } header;
  const unsigned char *path, *next, *end;
  OpusDecoder* decoder = nullptr;
  int decoded = 0;
  float packet[kPacket * 2];

  ~Track() { if (decoder) opus_decoder_destroy(decoder); }

  bool open(const unsigned char*& data, const unsigned char* limit, bool stereo) {
    static_assert(sizeof(Header) == 12 && sizeof(Vec3) == 12);
    if (limit - data < int(sizeof(Header))) return false;
    std::memcpy(&header, data, sizeof(header));
    if ((header.flags & Near) && (header.flags & Fixed)) return false;
    path = data + sizeof(header);
    const size_t points = stereo ? 0 : header.flags & Fixed ? 1 : header.count;
    const size_t bytes = (points + (header.flags & Near ? header.count : 0)) * sizeof(Vec3);
    if (bytes + header.bytes > size_t(limit - path)) return false;
    next = path + bytes;
    data = end = next + header.bytes;
    decoder = opus_decoder_create(Bank::kRate, stereo ? 2 : 1, nullptr);
    return decoder != nullptr;
  }

  Vec3 point(int i) const {
    Vec3 p;
    std::memcpy(&p, path + i * sizeof(p), sizeof(p));
    return p;
  }

  // The encoder's delay belongs to the individual track. Remove it before
  // aligning its first sample with its path and the other tracks.
  bool read(int block, float* out, int channels) {
    int sample = block * kFrames + header.preSkip;
    for (int left = kFrames; left > 0;) {
      while (sample >= decoded) {
        if (end - next < 2) return false;
        const int bytes = next[0] | (next[1] << 8);
        next += 2;
        if (!bytes || end - next < bytes ||
            opus_decode_float(decoder, next, bytes, packet, kPacket, 0) != kPacket) return false;
        next += bytes;
        decoded += kPacket;
      }
      const int n = std::min(left, decoded - sample);
      std::copy_n(packet + (kPacket + sample - decoded) * channels, n * channels, out);
      out += n * channels;
      sample += n;
      left -= n;
    }
    return true;
  }
};

double fade(double a, double b, double x) {
  const double u = std::clamp((x - a) / (b - a), 0., 1.);
  return u * u * (3 - 2 * u);
}

struct Master {
  double dc1 = 0, dc2 = 0, low = 0;
  float sample(double x, double envelope, double trim) {
    // Two 17 Hz high passes and a gentle 3.2 kHz shelf.
    constexpr double step = 6.283185307179586 / kRate;
    dc1 += (x - dc1) * (1 - std::exp(-step * 17));
    x -= dc1;
    dc2 += (x - dc2) * (1 - std::exp(-step * 17));
    x -= dc2;
    low += (x - low) * (1 - std::exp(-step * 3200));
    x = (x + .095 * (x - low)) * envelope;
    if (std::abs(x) > .59)
      x = std::copysign(.59 + .245 * std::tanh((std::abs(x) - .59) / .245), x);
    return static_cast<float>(x * trim);
  }
};

struct Mix {
  Track tracks[kVoices + 1];
  Bank bank;
  Master left, right;

  bool prepare() {
    const unsigned char* data = welcomeScore;
    const auto* end = data + welcomeScoreSize;
    for (int i = 0; i <= kVoices; ++i)
      if (!tracks[i].open(data, end, i == kVoices)) return false;
    return data == end && bank.prepare();
  }

  bool render(int index, const Mat4& toHead, float* out) {
    struct { float l[kFrames], r[kFrames]; } sum{};
    if (!tracks[kVoices].read(index, out, 2)) return false;
    for (int id = 0; id < kVoices; ++id) {
      Track& track = tracks[id];
      const auto& h = track.header;
      const int i = index - h.first;
      if (i < 0 || i >= h.count) continue;
      float mono[kFrames];
      if (!track.read(i, mono, 1)) return false;
      const Vec3 p = transformPoint(toHead, track.point(h.flags & Track::Fixed ? 0 : i));
      bank.add(id, normalize(p), mono, sum.l, sum.r);
      if (!(h.flags & Track::Near)) continue;
      // Extra pressure in the nearer ear along the two close trajectories.
      const Vec3 step = transformDir(toHead, track.point(h.count + i));
      for (int j = 0; j < kFrames; ++j) {
        const Vec3 at = p + step * (j - kFrames / 2);
        const float bias = .37 * (1 - fade(.34, .83, length(at))) * normalize(at).x;
        sum.l[j] -= bias * bank.ears[0][j];
        sum.r[j] += bias * bank.ears[1][j];
      }
    }
    for (int i = 0; i < kFrames; ++i) {
      const double t = (index * kFrames + i) / kRate;
      // The tail runs over Welcome.
      const double level = .51 * fade(0, .046, t) * (1 - fade(7.05, kDuration, t));
      const double trim = std::pow(10., .024 * fade(3.84, 3.86, t) * (1 - fade(4.15, 4.45, t)));
      out[2*i] = left.sample(out[2*i] + sum.l[i], level, trim);
      out[2*i+1] = right.sample(out[2*i+1] + sum.r[i], level, trim);
    }
    return true;
  }
};

// A short-lived stream on the default output. Bound the wait even if the
// server stops responding: quitting must never wait for the score to finish.
struct Output {
  static constexpr uint32_t bytes = kFrames * 2 * sizeof(float);
  pa_mainloop* loop = pa_mainloop_new();
  pa_context* context = nullptr;
  pa_stream* stream = nullptr;
  ~Output() {
    if (stream) {
      pa_stream_disconnect(stream);
      pa_stream_unref(stream);
    }
    if (context) {
      pa_context_disconnect(context);
      pa_context_unref(context);
    }
    if (loop) pa_mainloop_free(loop);
  }

  bool open() {
    if (!loop) return false;
    context = pa_context_new(pa_mainloop_get_api(loop), "VideoFrameVR");
    return context && pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) >= 0;
  }

  bool pump() {
    if (pa_mainloop_prepare(loop, 5000) < 0 || pa_mainloop_poll(loop) < 0 ||
        pa_mainloop_dispatch(loop) < 0) return false;
    const auto state = pa_context_get_state(context);
    if (!PA_CONTEXT_IS_GOOD(state)) return false;
    if (state != PA_CONTEXT_READY) return true;
    if (stream) return PA_STREAM_IS_GOOD(pa_stream_get_state(stream));
    const pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, Bank::kRate, 2};
    const pa_buffer_attr buffer{UINT32_MAX, 6 * bytes, UINT32_MAX, bytes, UINT32_MAX};
    const auto flags = pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_INTERPOLATE_TIMING |
                                         PA_STREAM_AUTO_TIMING_UPDATE);
    stream = pa_stream_new(context, "Welcome", &spec, nullptr);
    return stream && pa_stream_connect_playback(stream, nullptr, &buffer, flags, nullptr, nullptr) >= 0;
  }
};

template <class Pose>
void play(Clock::time_point placed, const std::atomic<bool>& stopped, Pose pose) {
  Output output;
  auto mix = std::make_unique<Mix>();
  if (!output.open() || !mix->prepare()) {
    std::fprintf(stderr, "Welcome: couldn't prepare spatial sound\n");
    return;
  }
  constexpr double blockTime = kFrames / kRate;
  int next = 0;
  while (!stopped && Clock::now() - placed < std::chrono::seconds(10) && output.pump()) {
    if (!output.stream || pa_stream_get_state(output.stream) != PA_STREAM_READY) continue;
    size_t room = pa_stream_writable_size(output.stream);
    if (room == size_t(-1) || room < Output::bytes) continue;
    pa_usec_t latency = 0;
    int negative = 0;
    const bool timed = pa_stream_get_latency(output.stream, &latency, &negative) == 0 && !negative;
    const double elapsed = std::chrono::duration<double>(Clock::now() - placed).count();
    const double audible = elapsed + (timed ? latency * 1e-6 : 0) - IntroAudio::lead;
    int due = std::lround(audible / blockTime);
    // Once started, follow the device clock. Only catch up after a stall.
    if (!next || (timed && due > next + 10)) next = std::max(next, due);
    for (; room >= Output::bytes && !stopped; room -= Output::bytes, ++due) {
      if (next >= kBlocks && elapsed > IntroAudio::lead + kDuration + .1) return;
      float samples[2 * kFrames]{};
      if ((next || due >= 0) && next < kBlocks && !mix->render(next++, pose(), samples)) return;
      if (pa_stream_write(output.stream, samples, sizeof(samples), nullptr, 0, PA_SEEK_RELATIVE) < 0)
        return;
    }
  }
}
}  // namespace
#endif

std::unique_ptr<IntroAudio> IntroAudio::start() {
#ifdef INTRO_SCORE
  auto audio = std::make_unique<IntroAudio>();
  try {
    audio->worker_ = std::thread([self = audio.get(), placed = Clock::now()] {
      play(placed, self->stopped_, [self] {
        std::lock_guard lock(self->mutex_);
        return self->toHead_;
      });
      self->stopped_ = true;
    });
  } catch (const std::system_error& error) {
    std::fprintf(stderr, "Welcome: couldn't start spatial sound: %s\n", error.what());
    return {};
  }
  return audio;
#else
  return {};
#endif
}

IntroAudio::~IntroAudio() {
  stopped_ = true;
  if (worker_.joinable()) worker_.join();
}

bool IntroAudio::follow(const Mat4& toHead) {
  if (stopped_) return false;
  std::unique_lock lock(mutex_, std::try_to_lock);
  if (lock) toHead_ = toHead;
  return true;
}
