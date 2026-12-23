// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "settings.h"
#include "video_format.h"

// Video mipmaps: which videos are sampled through mipmaps (trilinear): none,
// flat mono ones only (2D only), or all. The others sample their full-size
// level with Anti-shimmer (anti_shimmer.h); photos always have theirs. Kept
// as video_mipmaps, on or off as before the choice, and
// video_mipmaps_2d_only, which narrows on to flat mono videos.
enum class VideoMipmaps { Off, Flat, All };
constexpr int kVideoMipmapsCount = 3;

inline VideoMipmaps videoMipmaps(const Settings& s) {
  return !s.videoMipmaps ? VideoMipmaps::Off : s.videoMipmaps2dOnly ? VideoMipmaps::Flat : VideoMipmaps::All;
}

inline void setVideoMipmaps(Settings& s, VideoMipmaps m) {
  s.videoMipmaps = m != VideoMipmaps::Off;
  s.videoMipmaps2dOnly = m == VideoMipmaps::Flat;
}

// Whether a video of this format is sampled through mipmaps.
inline bool mipmapsFor(const Settings& s, const VideoFormat& f) {
  const VideoMipmaps m = videoMipmaps(s);
  return m == VideoMipmaps::All || (m == VideoMipmaps::Flat && f.flatMono());
}
