// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "title_timeline.h"
#include "video_format.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct Track {
  int64_t id = 0;
  std::string type;  // "audio", "sub" or "video"
  std::string title;
  std::string lang;
  std::string codec;
  bool selected = false;
  int64_t sourceId = -1;  // the container's ID for it (a transport stream's PID), -1 if none
  int64_t bitrate = 0;  // average bits/s reported by the container
  std::string profile;
  bool external = false, forced = false, commentary = false;
  bool hearingImpaired = false, visualImpaired = false;
  int channels = 0;
  std::string externalFile;  // for identifying an added subtitle in this load
};

// Source properties for Info. The decoded audio layout precedes any headphone mix.
struct MediaInfo {
  int64_t bytes = 0;
  int sampleRate = 0;
  std::string container, channels, transfer;
};

struct PlaybackState {
  // This many seconds are in hand, or as much as it keeps.
  bool buffered(double seconds) const {
    return readAhead || bufferedUntil - position >= seconds || (duration > 0 && bufferedUntil >= duration - 0.25);
  }
  // Keep background requests off a connection that's struggling to fill the buffer.
  bool bufferedForPreview() const {
    return buffered(8) && std::chrono::steady_clock::now() >= previewFrom;
  }

  std::chrono::steady_clock::time_point previewFrom{};  // StreamPreview::from
  double position = 0;  // seconds
  double duration = 0;  // seconds, 0 if unknown
  double speed = 1;
  double bufferedUntil = 0;  // seconds: how far ahead the stream is already downloaded
  bool readAhead = false;  // it has read as far ahead as it keeps, and waits (mpv's demuxer-cache-idle)
  bool paused = false;
  double volume = 100;
  bool muted = false;
  std::string title;
  std::vector<Track> tracks;
  std::string subtitleText;  // the subtitle line showing right now, as plain text
  bool endReached = false;            // stopped at the end of the file
  // What is playing, for the menu's info line.
  std::string videoCodec;   // e.g. "hevc"
  std::string pixelFormat;  // e.g. "p010" (10 bit)
  double fps = 0;
  std::string audioCodec;   // e.g. "opus"
  int audioChannels = 0;
  MediaInfo media;
  std::vector<Chapter> chapters;
  int chapter = -1;  // the current one, -1 = before the first / none
  unsigned chaptersRevision = 0;  // counts the times chapters changed
  TwoViews views = TwoViews::No;  // 3D Blu-ray (MVC) video: as mpv decodes it
  // The A-B loop's points in seconds (VideoPlayer::cycleLoop()): it loops
  // once both are set.
  std::optional<double> loopStart, loopEnd;
};
