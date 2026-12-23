#pragma once

#include <string>
#include <vector>

// What plays smoothly here for ordinary streams (VideoPlayer::decodes()),
// as Relay is told it: DeoVR's codec names ("hevc" for H.265), and
// whether by hardware.
struct Decodes {
  std::vector<std::string> codecs;
  bool hardware = false;
  std::vector<std::string> tenBit;  // subset that can also play 10-bit pictures
};
