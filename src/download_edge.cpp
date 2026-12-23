// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "download_edge.h"

#include "file_util.h"

#include <algorithm>

void DownloadEdge::load(const std::string& path) {
  partial_ = isPartialDownload(path);
  largest_ = 0;
  seekingSince_.reset();
}

void DownloadEdge::stop() {
  partial_ = false;
  seekingSince_.reset();
}

void DownloadEdge::grow(double& duration, double reached, bool loaded) {
  if (!partial_) return;
  if (loaded) largest_ = std::max(largest_, reached);
  duration = largest_;
}

void DownloadEdge::seeking(bool on, double now) {
  if (!on) seekingSince_.reset();
  else if (!seekingSince_) seekingSince_ = now;
}

bool DownloadEdge::seekWaits(double now, double after) const {
  return partial_ && seekingSince_ && now - *seekingSince_ > after;
}
