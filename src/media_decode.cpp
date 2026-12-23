// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "media_decode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace {

AVFormatContext* openMedia(const std::string& path, RemoteAvio& remote, Interrupt& interrupt, int requestBytes) {
  AVFormatContext* format = avformat_alloc_context();
  if (!format) return nullptr;
  format->interrupt_callback = {Interrupt::check, &interrupt};
  if (!remote.attach(format, path, requestBytes)) {
    avformat_free_context(format);
    return nullptr;
  }
  if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0) return nullptr;
  if (avformat_find_stream_info(format, nullptr) < 0) {
    avformat_close_input(&format);
    return nullptr;
  }
  return format;
}

}  // namespace

MediaInput::MediaInput(const std::string& path, Interrupt& interrupt, int requestBytes)
    : format_(openMedia(path, remote_, interrupt, requestBytes)) {}

MediaInput::~MediaInput() {
  avformat_close_input(&format_);  // before remote_ frees its IO
}

AVCodecContext* openVideoDecoder(AVFormatContext* format, int& stream,
                                 const std::function<void(AVCodecContext*)>& configure) {
  const AVCodec* decoder = nullptr;
  stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
  if (stream < 0 || !decoder) return nullptr;
  AVCodecContext* codec = avcodec_alloc_context3(decoder);
  if (!codec || avcodec_parameters_to_context(codec, format->streams[stream]->codecpar) < 0) {
    avcodec_free_context(&codec);
    return nullptr;
  }
  configure(codec);
  if (avcodec_open2(codec, decoder, nullptr) < 0) avcodec_free_context(&codec);
  return codec;
}

bool decodeFirstFrame(AVFormatContext* format, AVCodecContext* codec, int stream,
                      AVPacket* packet, AVFrame* frame, int limit, Interrupt& interrupt) {
  bool got = false, ended = false;
  for (int reads = 0; !got && reads < limit && !Interrupt::check(&interrupt); ++reads) {
    if (!ended && av_read_frame(format, packet) < 0) {
      ended = true;
      avcodec_send_packet(codec, nullptr);  // drain what the decoder holds
    } else if (!ended) {
      if (packet->stream_index == stream) avcodec_send_packet(codec, packet);
      av_packet_unref(packet);
    }
    got = avcodec_receive_frame(codec, frame) == 0;
    if (ended && !got) break;
  }
  return got && !Interrupt::check(&interrupt);
}

bool decodeKeyframe(AVFormatContext* format, AVCodecContext* codec, int stream, AVPacket* packet,
                    AVFrame* frame, int limit, Interrupt& interrupt) {
  int reads = 0;
  for (;; ++reads) {
    if (reads >= limit || Interrupt::check(&interrupt) || av_read_frame(format, packet) < 0)
      return false;
    if (packet->stream_index == stream) break;
    av_packet_unref(packet);
  }
  return decodeKeyPacket(format, codec, stream, packet, frame, limit - reads, interrupt);
}

bool decodeKeyPacket(AVFormatContext* format, AVCodecContext* codec, int stream, AVPacket* packet,
                     AVFrame* frame, int limit, Interrupt& interrupt) {
  avcodec_send_packet(codec, packet);
  bool got = avcodec_receive_frame(codec, frame) == 0;
  if (!got) {
    avcodec_send_packet(codec, nullptr);
    // One field of two comes out as a picture with every other row missing.
    got = avcodec_receive_frame(codec, frame) == 0 && !(frame->flags & AV_FRAME_FLAG_INTERLACED);
    if (!got) {
      av_frame_unref(frame);
      avcodec_flush_buffers(codec);
      avcodec_send_packet(codec, packet);
    }
  }
  av_packet_unref(packet);
  if (got) return !Interrupt::check(&interrupt);
  return decodeFirstFrame(format, codec, stream, packet, frame, limit, interrupt);
}
