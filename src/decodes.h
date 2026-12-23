// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <memory>
#include <string>
#include <vector>

struct DecodeLimits;

// What plays smoothly here for ordinary streams (VideoPlayer::decodes()),
// as Relay is told it: DeoVR's codec names ("hevc" for H.265), and
// whether by hardware.
struct Decodes {
  std::vector<std::string> codecs;
  bool hardware = false;
  std::vector<std::string> tenBit;  // subset that can also play 10-bit pictures
  std::shared_ptr<const DecodeLimits> limits;
};

// Negotiation limits, not a list of every decoder linked into the player.
// Several routes can play one codec. Zero or missing input facts are unknown.
struct DecodeLimits {
  enum class Path { Hardware, Software, Automatic };
  struct Video {
    std::string codec;
    std::vector<std::string> profiles;
    int bits, width, height;
    double fps;
    Path path;
  };
  std::vector<Video> video;
  std::vector<std::string> containers, audio, subtitles;
  int audioChannels = 0;
  bool pq = false, hlg = false;
  std::vector<int> dolbyVisionBase;  // playable base, not enhancement layers
  bool mvcOriginal = true;  // accept the file, player determines one or both views
};

void describeDecodes(Decodes& out, const std::string& hwdec, bool standalone, bool hardwareAv1);
