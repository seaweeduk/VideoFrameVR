// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct SwsContext;
struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;

// The first picture of an image file in memory, by FFmpeg's decoder `codec`
// (an AVCodecID). A JPEG decodes at 1/2^lowres size, which costs a fraction
// of a full decode. Null on failure; the caller frees it (av_frame_free).
AVFrame* decodeStill(const uint8_t* data, size_t bytes, int codec, int lowres = 0);

// A swscale context (`cached` reused when it fits, as sws_getCachedContext)
// converting the left `srcWidth` columns of a decoded frame to `width` ×
// `height` pixels of `dstFormat`, with the frame's own range and matrix.
// FFmpeg's deprecated full-range formats (yuvj*, e.g. from JPEGs) are given
// as their plain formats with full range, which swscale otherwise warns
// about for every image. Null on failure.
SwsContext* frameScaler(SwsContext* cached, const AVFrame* frame, int srcWidth, int width,
                        int height, int dstFormat, int flags);

// Scales a decoded frame with `sws` into tightly packed 32-bit pixels
// (width × height), safely: swscale may write past a row's end.
bool scaleInto(SwsContext* sws, const AVFrame* frame, int width, int height,
               std::vector<uint32_t>& pixels);

// Puts a decoded photo's transparent parts on white, for the photo and its
// thumbnail. One without any keeps its pixels as they are, and so does a TIFF
// (`codec`): its fourth channel can be a saved selection. False on failure.
bool fillTransparent(const AVCodecContext* codec, AVFrame* frame);

// How a decoded frame is to be turned to stand upright (its display matrix:
// a camera's orientation).
struct FrameTurn {
  bool flipped = false;  // first upside down (with the turn: mirrored)
  int degrees = 0;       // then clockwise: 0, 90, 180 or 270
  bool sideways() const { return degrees % 180 != 0; }
};
FrameTurn frameRotation(const AVFrame* frame);

// Turns a picture of 32-bit pixels upright.
void rotatePixels(std::vector<uint32_t>& pixels, int& width, int& height, FrameTurn turn);

// Gives a frame of `format`'s video `stream` the pixel shape and colours the
// player takes it to have: the file's shape before the frame's own, the
// frame's colours before the file's, and without a matrix in either BT.709
// for HD and BT.601 below. Before any cropping, which would hide its size.
void labelAsPlayed(AVFormatContext* format, int stream, AVFrame* frame);

// A pixel's width over its height.
double pixelAspect(const AVFrame* frame);

// Scales a video's frame to the picture the player shows of it, upright and
// `width` x `height`: opaque, in cairo's byte order, HDR tone-mapped. `sws` is
// reused when it fits, as frameScaler()'s `cached`, and the caller's to free.
bool scaleAsPlayed(SwsContext*& sws, const AVFrame* frame, int width, int height, int flags,
                   std::vector<uint32_t>& pixels);
