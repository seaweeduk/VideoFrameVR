// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// VideoPlayer's partial download (isPartialDownload()) where its data ends:
// its duration only grows, and a seek sent from the end of its data drops
// mpv's buffers first, as more may have come since. Nothing changes for any
// other file. Same thread as VideoPlayer.
class DownloadEdge {
 public:
  void load(const std::string& path);
  void stop();
  bool partial() const { return partial_; }

  // mpv's duration, or a position or the cache's end it reached, for the
  // file mpv has loaded (`loaded`; earlier values may be the last file's):
  // a partial download's `duration` is the largest of them, 0 until one.
  void grow(double& duration, double reached, bool loaded);
  // A seek from here drops mpv's buffers first (SeekQueue::send()): its
  // demuxer remembers where the data ended.
  bool dropBeforeSeek(bool endReached) const { return partial_ && endReached; }

 private:
  bool partial_ = false;
  double largest_ = 0;        // seconds, of this file
};
