// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "media_decode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <cstring>
#include <utility>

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

// FFmpeg 9.1 has the streams in entries and the side data in the group.
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(63, 10, 100)
unsigned streamCount(const AVStreamGroup* group) { return group->nb_entries; }
const AVStream* streamOf(const AVStreamGroup* group, unsigned i) { return group->entries[i]->stream; }
const AVPacketSideData* groupData(const AVStreamGroup* group, AVPacketSideDataType type) {
  return av_packet_side_data_get(group->coded_side_data, group->nb_coded_side_data, type);
}
#else
unsigned streamCount(const AVStreamGroup* group) { return group->nb_streams; }
const AVStream* streamOf(const AVStreamGroup* group, unsigned i) { return group->streams[i]; }
const AVPacketSideData* groupData(const AVStreamGroup* group, AVPacketSideDataType type) {
  const AVStreamGroupTileGrid* grid = group->params.tile_grid;
  return av_packet_side_data_get(grid->coded_side_data, grid->nb_coded_side_data, type);
}
#endif

// The tiles of the photo in `format`, if that is how it is stored (phones'
// HEIC photos are): each a stream with one picture. Null otherwise, also for
// pictures laid over each other, which FFmpeg reports in the same way.
const AVStreamGroup* tiledPhoto(const AVFormatContext* format) {
  for (unsigned i = 0; i < format->nb_stream_groups; ++i) {
    const AVStreamGroup* group = format->stream_groups[i];
    if (group->type != AV_STREAM_GROUP_PARAMS_TILE_GRID ||
        !(group->disposition & AV_DISPOSITION_DEFAULT))
      continue;
    const AVStreamGroupTileGrid& grid = *group->params.tile_grid;
    int64_t uncovered = int64_t{grid.coded_width} * grid.coded_height;
    for (unsigned tile = 0; tile < grid.nb_tiles; ++tile) {
      const AVCodecParameters& picture = *streamOf(group, grid.offsets[tile].idx)->codecpar;
      uncovered -= int64_t{picture.width} * picture.height;
    }
    if (uncovered == 0) return group;
  }
  return nullptr;
}

// Copies a decoded tile to its place in `frame`, which the first one makes.
bool placeTile(const AVStreamGroupTileGrid& grid, int x, int y, const AVFrame* tile, AVFrame* frame) {
  if (!frame->buf[0]) {
    frame->format = tile->format;
    frame->width = grid.coded_width;
    frame->height = grid.coded_height;
    if (av_frame_copy_props(frame, tile) < 0 || av_frame_get_buffer(frame, 0) < 0) return false;
  }
  AVFrame* place = av_frame_clone(frame);
  if (!place) return false;
  place->crop_left = x;
  place->crop_top = y;
  const bool ok = place->format == tile->format &&
                  av_frame_apply_cropping(place, AV_FRAME_CROP_UNALIGNED) >= 0 &&
                  av_frame_copy(place, tile) >= 0;
  av_frame_free(&place);
  return ok;
}

// A tiled photo as one picture. One decoder takes all the tiles, so they
// decode side by side on its threads.
bool decodeTiles(AVFormatContext* format, const AVStreamGroup* photo, AVCodecContext* codec,
                 AVPacket* packet, AVFrame* frame, Interrupt& interrupt) {
  const AVStreamGroupTileGrid& grid = *photo->params.tile_grid;
  AVFrame* tile = av_frame_alloc();
  bool ok = tile != nullptr;
  unsigned unread = streamCount(photo), placed = 0;
  while (ok && unread > 0 && !Interrupt::check(&interrupt) && av_read_frame(format, packet) >= 0) {
    unsigned index = 0;
    while (index < streamCount(photo) && streamOf(photo, index)->index != packet->stream_index) ++index;
    if (index < streamCount(photo)) {
      packet->pts = index;  // the tile's frame comes out with it
      avcodec_send_packet(codec, packet);
      if (--unread == 0) avcodec_send_packet(codec, nullptr);
    }
    av_packet_unref(packet);
    while (ok && avcodec_receive_frame(codec, tile) == 0) {
      for (unsigned i = 0; ok && i < grid.nb_tiles; ++i) {
        if (grid.offsets[i].idx != tile->pts) continue;
        ok = placeTile(grid, grid.offsets[i].horizontal, grid.offsets[i].vertical, tile, frame);
        ++placed;
      }
    }
  }
  av_frame_free(&tile);
  if (!ok || placed != grid.nb_tiles || Interrupt::check(&interrupt)) return false;
  frame->crop_right = frame->width - grid.width;
  frame->crop_bottom = frame->height - grid.height;
  if (av_frame_apply_cropping(frame, AV_FRAME_CROP_UNALIGNED) < 0) return false;
  // The whole photo's orientation and colours.
  for (const auto& [from, to] : {std::pair{AV_PKT_DATA_DISPLAYMATRIX, AV_FRAME_DATA_DISPLAYMATRIX},
                                 std::pair{AV_PKT_DATA_ICC_PROFILE, AV_FRAME_DATA_ICC_PROFILE}}) {
    const AVPacketSideData* data = groupData(photo, from);
    if (!data) continue;
    av_frame_remove_side_data(frame, to);
    AVFrameSideData* side = av_frame_new_side_data(frame, to, data->size);
    if (!side) return false;
    std::memcpy(side->data, data->data, data->size);
  }
  return true;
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
  const AVStreamGroup* photo = tiledPhoto(format);
  stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, photo ? streamOf(photo, 0)->index : -1, -1,
                               &decoder, 0);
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
  if (const AVStreamGroup* photo = tiledPhoto(format))
    return decodeTiles(format, photo, codec, packet, frame, interrupt);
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
  if (tiledPhoto(format))
    return decodeFirstFrame(format, codec, stream, packet, frame, limit, interrupt);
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
