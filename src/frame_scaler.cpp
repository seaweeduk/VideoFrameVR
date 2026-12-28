// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_scaler.h"

#include "hdr_picture.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

AVFrame* decodeStill(const uint8_t* data, size_t bytes, int codecId, int lowres) {
  const AVCodec* decoder = avcodec_find_decoder(static_cast<AVCodecID>(codecId));
  if (!decoder) return nullptr;
  AVCodecContext* codec = avcodec_alloc_context3(decoder);
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  bool ok = false;
  do {
    if (!codec || !packet || !frame) break;
    codec->thread_count = 1;
    codec->lowres = std::min<int>(lowres, decoder->max_lowres);
    if (avcodec_open2(codec, decoder, nullptr) < 0) break;
    if (av_new_packet(packet, static_cast<int>(bytes)) < 0) break;
    std::memcpy(packet->data, data, bytes);
    packet->flags |= AV_PKT_FLAG_KEY;
    if (avcodec_send_packet(codec, packet) < 0) break;
    avcodec_send_packet(codec, nullptr);
    ok = avcodec_receive_frame(codec, frame) == 0 && frame->width > 0 && frame->height > 0;
  } while (false);
  av_packet_free(&packet);
  avcodec_free_context(&codec);
  if (!ok) av_frame_free(&frame);
  return frame;
}

SwsContext* frameScaler(SwsContext* cached, const AVFrame* frame, int srcWidth, int width,
                        int height, int dstFormat, int flags) {
  auto format = static_cast<AVPixelFormat>(frame->format);
  bool fullRange = frame->color_range == AVCOL_RANGE_JPEG;
  switch (format) {
    case AV_PIX_FMT_YUVJ420P: format = AV_PIX_FMT_YUV420P; fullRange = true; break;
    case AV_PIX_FMT_YUVJ422P: format = AV_PIX_FMT_YUV422P; fullRange = true; break;
    case AV_PIX_FMT_YUVJ444P: format = AV_PIX_FMT_YUV444P; fullRange = true; break;
    case AV_PIX_FMT_YUVJ440P: format = AV_PIX_FMT_YUV440P; fullRange = true; break;
    case AV_PIX_FMT_YUVJ411P: format = AV_PIX_FMT_YUV411P; fullRange = true; break;
    default: break;
  }
  SwsContext* sws = sws_getCachedContext(cached, srcWidth, frame->height, format, width, height,
                                         static_cast<AVPixelFormat>(dstFormat), flags, nullptr,
                                         nullptr, nullptr);
  if (!sws) return nullptr;
  const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(format);
  if (desc && !(desc->flags & AV_PIX_FMT_FLAG_RGB)) {
    int *inverse, *table, srcRange, dstRange, brightness, contrast, saturation;
    if (sws_getColorspaceDetails(sws, &inverse, &srcRange, &table, &dstRange, &brightness,
                                 &contrast, &saturation) >= 0) {
      // BT.2020 for pictures only: samples in YUV keep the decoder's values.
      const AVPixFmtDescriptor* out = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(dstFormat));
      const bool bt2020 = out && (out->flags & AV_PIX_FMT_FLAG_RGB) &&
                          (frame->colorspace == AVCOL_SPC_BT2020_NCL ||
                           frame->colorspace == AVCOL_SPC_BT2020_CL);
      const int matrix = frame->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709
                         : bt2020                             ? SWS_CS_BT2020
                                                              : SWS_CS_DEFAULT;
      sws_setColorspaceDetails(sws, sws_getCoefficients(matrix), fullRange ? 1 : 0, table,
                               dstRange, brightness, contrast, saturation);
    }
  }
  return sws;
}

// swscale may write past the end of a row (it works in SIMD blocks), so it
// gets padded rows; the result is then copied into tightly packed pixels.
bool scaleInto(SwsContext* sws, const AVFrame* frame, int width, int height,
               std::vector<uint32_t>& pixels) {
  const int stride = (width * 4 + 63) & ~63;
  std::vector<uint8_t> padded(static_cast<size_t>(stride) * (height + 2) + 256);
  uint8_t* planes[4] = {padded.data(), nullptr, nullptr, nullptr};
  int strides[4] = {stride, 0, 0, 0};
  if (sws_scale(sws, frame->data, frame->linesize, 0, frame->height, planes, strides) <= 0)
    return false;
  pixels.resize(static_cast<size_t>(width) * height);
  for (int y = 0; y < height; ++y)
    std::memcpy(&pixels[static_cast<size_t>(y) * width], padded.data() + static_cast<size_t>(y) * stride,
                static_cast<size_t>(width) * 4);
  return true;
}

namespace {

constexpr uint32_t kBehindTransparent = 255;  // white: each colour's value

bool hasTransparency(const AVFrame* frame) {
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
  if (!d || !(d->flags & AV_PIX_FMT_FLAG_ALPHA)) return false;
  const bool palette = d->flags & AV_PIX_FMT_FLAG_PAL;
  const auto* colours = reinterpret_cast<const uint32_t*>(frame->data[1]);
  const AVComponentDescriptor& alpha = d->comp[d->nb_components - 1];
  for (int y = 0; y < frame->height; ++y) {
    const uint8_t* row = frame->data[alpha.plane] + static_cast<ptrdiff_t>(y) * frame->linesize[alpha.plane];
    uint32_t all = 255;  // stays so while every byte of alpha is full
    if (palette) {
      for (int x = 0; x < frame->width; ++x) all &= colours[row[x]] >> 24;
    } else {
      for (int byte = 0; byte < (alpha.depth + 7) / 8; ++byte)
        for (int x = 0; x < frame->width; ++x) all &= row[x * alpha.step + alpha.offset + byte];
    }
    if (all != 255) return true;
  }
  return false;
}

}  // namespace

bool fillTransparent(const AVCodecContext* codec, AVFrame* frame) {
  if (codec->codec_id == AV_CODEC_ID_TIFF || !hasTransparency(frame)) return true;
  AVFrame* filled = av_frame_alloc();
  SwsContext* sws = frameScaler(nullptr, frame, frame->width, frame->width, frame->height,
                                AV_PIX_FMT_RGBA, SWS_BICUBIC);
  bool ok = false;
  if (filled && sws) {
    filled->format = AV_PIX_FMT_RGBA;
    filled->width = frame->width;
    filled->height = frame->height;
    ok = av_frame_get_buffer(filled, 0) >= 0 && av_frame_copy_props(filled, frame) >= 0 &&
         sws_scale(sws, frame->data, frame->linesize, 0, frame->height, filled->data,
                   filled->linesize) > 0;
  }
  sws_freeContext(sws);
  for (int y = 0; ok && y < filled->height; ++y) {
    uint8_t* pixel = filled->data[0] + static_cast<ptrdiff_t>(y) * filled->linesize[0];
    for (int x = 0; x < filled->width; ++x, pixel += 4) {
      const uint32_t alpha = pixel[3];
      for (int c = 0; c < 3; ++c)
        pixel[c] = static_cast<uint8_t>((pixel[c] * alpha + kBehindTransparent * (255 - alpha) + 127) / 255);
      pixel[3] = 255;
    }
  }
  if (ok) {
    av_frame_unref(frame);
    av_frame_move_ref(frame, filled);
  }
  av_frame_free(&filled);
  return ok;
}

FrameTurn frameRotation(const AVFrame* frame) {
  const AVFrameSideData* side = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);
  if (!side) return {};
  const auto* m = reinterpret_cast<const int32_t*>(side->data);
  const double angle = av_display_rotation_get(m);
  if (std::isnan(angle)) return {};
  FrameTurn turn;
  turn.flipped = static_cast<int64_t>(m[0]) * m[4] < static_cast<int64_t>(m[1]) * m[3];
  const int clockwise = ((static_cast<int>(std::lround(-angle)) % 360) + 360) % 360;
  if (clockwise % 90 == 0) turn.degrees = clockwise;
  return turn;
}

void rotatePixels(std::vector<uint32_t>& pixels, int& width, int& height, FrameTurn turn) {
  const int w = width, h = height, degrees = turn.degrees;
  if (turn.flipped)
    for (int y = 0; y < h / 2; ++y)
      std::swap_ranges(pixels.begin() + static_cast<ptrdiff_t>(y) * w,
                       pixels.begin() + static_cast<ptrdiff_t>(y + 1) * w,
                       pixels.begin() + static_cast<ptrdiff_t>(h - 1 - y) * w);
  if (degrees == 0) return;
  std::vector<uint32_t> out(pixels.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const uint32_t p = pixels[static_cast<size_t>(y) * w + x];
      if (degrees == 180) out[static_cast<size_t>(h - 1 - y) * w + (w - 1 - x)] = p;
      else if (degrees == 90) out[static_cast<size_t>(x) * h + (h - 1 - y)] = p;
      else out[static_cast<size_t>(w - 1 - x) * h + y] = p;
    }
  pixels.swap(out);
  if (turn.sideways()) std::swap(width, height);
}

void labelAsPlayed(AVFormatContext* format, int stream, AVFrame* frame) {
  const AVCodecParameters* file = format->streams[stream]->codecpar;
  const AVRational shape = av_guess_sample_aspect_ratio(format, format->streams[stream], frame);
  // An AVI header's shape that would stand a wide picture upright is wrong:
  // the video's own counts (packaging/mpv/mpv-avi-shape.patch).
  if (std::strcmp(format->iformat->name, "avi") != 0 || frame->width <= frame->height ||
      int64_t{frame->width} * shape.num >= int64_t{frame->height} * shape.den)
    frame->sample_aspect_ratio = shape;
  if (frame->color_trc == AVCOL_TRC_UNSPECIFIED) frame->color_trc = file->color_trc;
  if (frame->colorspace == AVCOL_SPC_UNSPECIFIED) frame->colorspace = file->color_space;
  if (frame->colorspace == AVCOL_SPC_UNSPECIFIED)
    frame->colorspace =
        frame->width >= 1280 || frame->height > 576 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
}

double pixelAspect(const AVFrame* frame) {
  const double aspect = av_q2d(frame->sample_aspect_ratio);
  return aspect > 0 ? aspect : 1;  // NaN where it isn't known
}

bool scaleAsPlayed(SwsContext*& sws, const AVFrame* frame, int width, int height, int flags,
                   std::vector<uint32_t>& pixels) {
  const FrameTurn turn = frameRotation(frame);
  if (turn.sideways()) std::swap(width, height);
  const bool pq = frame->color_trc == AVCOL_TRC_SMPTE2084;
  const bool hdr = pq || frame->color_trc == AVCOL_TRC_ARIB_STD_B67;
  // The tone curve would show what swscale's faster conversion rounds off.
  if (hdr) flags |= SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;
  sws = frameScaler(sws, frame, frame->width, width, height,
                    hdr ? AV_PIX_FMT_X2RGB10LE : AV_PIX_FMT_BGRA, flags);
  if (!sws || !scaleInto(sws, frame, width, height, pixels)) return false;
  if (hdr) toneMap(pixels, pq ? HdrSignal::Pq : HdrSignal::Hlg);
  rotatePixels(pixels, width, height, turn);
  return true;
}
