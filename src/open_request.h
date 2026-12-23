#pragma once

#include "video_format.h"

#include <optional>
#include <string>

// A lasting name for a video whose address changes (a signed link made
// again at each lookup), given by the program that opens it. The library
// keeps the video's settings and where it was left under it, not under the
// address. Names from different issuers never meet.
struct VideoKey {
  std::string issuer;  // who named it: "control" for the control socket
  std::string id;      // the issuer's own name for the video
};

// What to open, and what its caller knows about it that the app would
// otherwise work out from the address. Every open goes through one
// (PlaybackSession::open()), and the player's reopens replay it.
struct OpenRequest {
  std::string path;   // a file or an address
  std::string title;  // shown as its title; empty: the player's, or a link's name
  // Its projection and eyes, below what the user chose for the video and
  // in place of what the app would detect (PlaybackSession::formatGuess()).
  // Never stored as the user's choice.
  std::optional<VideoFormat> format;
  // For a link: the video is kept under this, and its address is not read
  // to recognise it. Ignored for a file or a server's scene, which are known
  // by their content. A key is a video's: a photo is kept by its address.
  std::optional<VideoKey> key;
  // Seconds to start at (0 too). None: where it was left, if that is
  // remembered, else where the player starts it (a live stream near its
  // newest part).
  std::optional<double> start;
  bool resume = true;  // false: neither resumed nor its position kept
  // A link to a live stream: it has no length and no fixed start, so it
  // opens at its newest part (any start is ignored), is never resumed,
  // counted or fingerprinted, and follows its newest part as it plays
  // (LiveEdge). Ignored for a file.
  bool live = false;
  // The caller's name for this request, echoed by the status while it is
  // what is open.
  std::string tag;
  // What remotes may see instead of a private playback address.
  // Empty: report the requested path as usual.
  std::string reportPath;
};
