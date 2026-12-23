// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "keyframes.h"

#include "media_decode.h"
#include "frame_scaler.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>

Keyframes::Keyframes(const std::string& path, Interrupt& interrupt, int requestBytes)
    : interrupt_(interrupt), input_(path, interrupt_, requestBytes), preview_(requestBytes > 0) {
  AVFormatContext* format = input_.format();
  if (!format || format->duration <= 0) return;
  codec_ = openVideoDecoder(format, stream_, [](AVCodecContext* c) {
    c->thread_count = 2;
    c->skip_frame = AVDISCARD_NONKEY;
    c->skip_loop_filter = AVDISCARD_ALL;
    c->flags2 |= AV_CODEC_FLAG2_FAST;
  });
  if (!codec_) return;
  // Nothing of the sound, the subtitles or other renditions is read.
  for (unsigned i = 0; i < format->nb_streams; ++i)
    if (static_cast<int>(i) != stream_) format->streams[i]->discard = AVDISCARD_ALL;
  duration_ = double(format->duration) / AV_TIME_BASE;
}

Keyframes::~Keyframes() {
  av_frame_free(&frame_);
  sws_freeContext(sws_);
  avcodec_free_context(&codec_);
}

const AVFrame* Keyframes::at(double fraction, bool after) {
  AVFormatContext* format = input_.format();
  auto time = static_cast<int64_t>(duration_ * fraction * AV_TIME_BASE);
  // From the video's first timestamp (hours in, in some MPEG-TS files).
  if (after && format->start_time != AV_NOPTS_VALUE) time += format->start_time;
  // A forward seek in a fragmented preview may read through many fragments.
  if ((after && !preview_ ? avformat_seek_file(format, -1, time, time, INT64_MAX, 0)
             : av_seek_frame(format, -1, time, AVSEEK_FLAG_BACKWARD)) < 0)
    return nullptr;
  avcodec_flush_buffers(codec_);
  if (!frame_ && !(frame_ = av_frame_alloc())) return nullptr;
  av_frame_unref(frame_);
  keyDts_ = AV_NOPTS_VALUE;
  // Its packet alone, then the end of input: the decoder holds a frame back
  // until the next it decodes, here the next keyframe, seconds of video on.
  AVPacket* packet = av_packet_alloc();
  bool got = false;
  for (int reads = 0; packet && reads < 2000 && !Interrupt::check(&interrupt_); ++reads) {
    if (av_read_frame(format, packet) < 0) break;
    const bool key = packet->stream_index == stream_ && (packet->flags & AV_PKT_FLAG_KEY);
    if (key) {
      keyDts_ = packet->dts;
      avcodec_send_packet(codec_, packet);
    }
    av_packet_unref(packet);
    if (!key) continue;
    avcodec_send_packet(codec_, nullptr);
    got = avcodec_receive_frame(codec_, frame_) == 0;
    break;
  }
  av_packet_free(&packet);
  return got && frame_->width > 0 && frame_->height > 0 ? frame_ : nullptr;
}

int64_t Keyframes::keyTime() const {
  return frame_ && frame_->best_effort_timestamp != AV_NOPTS_VALUE ? frame_->best_effort_timestamp : keyDts_;
}

bool Keyframes::shrink(const AVFrame* frame, int width, bool luma, Sample& out, int height) {
  out.width = width;
  out.height = height > 0 ? height : std::max(
      2, static_cast<int>(std::lround(double(width) * frame->height / frame->width / 2)) * 2);
  sws_ = frameScaler(sws_, frame, frame->width, out.width, out.height,
                     luma ? AV_PIX_FMT_GRAY8 : AV_PIX_FMT_YUV444P, SWS_AREA);
  if (!sws_) return false;
  // Padded: swscale writes in SIMD blocks.
  const int planes = luma ? 1 : 3, bytes = out.width;
  const int stride = (bytes + 63) & ~63;
  std::vector<uint8_t> scaled[3];
  uint8_t* data[4] = {};
  int strides[4] = {};
  for (int p = 0; p < planes; ++p) {
    scaled[p].resize(static_cast<size_t>(stride) * (out.height + 2) + 256);
    data[p] = scaled[p].data();
    strides[p] = stride;
  }
  if (sws_scale(sws_, frame->data, frame->linesize, 0, frame->height, data, strides) <= 0)
    return false;
  for (int p = 0; p < planes; ++p) {
    out.plane[p].resize(static_cast<size_t>(bytes) * out.height);
    for (int y = 0; y < out.height; ++y)
      std::copy_n(scaled[p].data() + static_cast<size_t>(y) * stride, bytes,
                  out.plane[p].data() + static_cast<size_t>(y) * bytes);
  }
  return true;
}
