// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "video_format.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct MovieTvPlayback;
struct RelayAbout;
struct StreamOpen;
struct TitleTimeline;

// A lasting name for a video whose address changes (a signed link made
// again at each lookup), given by the program that opens it. The library
// keeps the video's settings and where it was left under it, not under the
// address. Names from different issuers never meet.
struct VideoKey {
  std::string issuer;  // who named it: "control" for the control socket
  std::string id;      // the issuer's own name for the video
};

// One playable address. Picture and sound can be separate files. A site
// may limit the size of each HTTP request on both (0: no limit).
struct StreamSource {
  std::string path, sound;
  int requestBytes = 0;
  int lines = 0, fps = 0;
  // How its picture wraps around the viewer, when its sender says: sizes
  // of one video can differ (a VR video's smaller sizes can be a flat
  // picture). Above the open's own format; never stored as the user's choice.
  std::optional<VideoFormat> format;

  bool flat() const { return format && format->projection == Projection::Flat; }
  bool vr() const { return format && format->projection != Projection::Flat; }
};

// A flat file for seek previews and picture checks, shared by all sizes.
struct StreamPreview {
  std::string path;
  std::chrono::steady_clock::time_point from{};  // its site refuses it until then
};

// One source per size, largest first. A single unsized source can also
// carry a sound file or request limit.
struct StreamQualities {
  std::vector<StreamSource> sources;
  StreamPreview preview;

  bool anyVr() const {
    return std::any_of(sources.begin(), sources.end(), [](const StreamSource& s) { return s.vr(); });
  }

  const StreamSource& choose(int limit) const {
    for (const auto& source : sources)
      if (!limit || source.lines <= limit) return source;
    return sources.back();
  }
};

struct SubtitleFile {
  std::string url;  // readable locator or absolute path, valid through retries
  std::string title, lang;
  bool selected = false;
  std::shared_ptr<const void> backing;  // keep an anonymous file open through retries
  std::string streamId;  // original server subtitle id, never a search result id
  std::string searchId;  // local handle for this watch; both ids empty for a browsed file
  std::string locator;  // browsed path before conversion to an mpv URL
};

// Indices count all streams in the original file, including video.
// No audio choice means automatic. No subtitle choice means Off.
struct InitialTracks {
  std::optional<int> audioIndex, subtitleIndex;
  std::vector<SubtitleFile> external;
};

// What the player needs for one load and its retries. The session keeps
// the identity of the video and the other qualities.
struct PlayerLoad {
  StreamSource source;
  std::string title;
  std::optional<double> start;
  bool live = false;
  bool paused = false;
  bool hardwareOnly = false;
  std::optional<InitialTracks> tracks;
  double titleDuration = 0;  // seconds, 0: use the player's duration
  struct Part {
    double begin, end;  // title seconds, [begin, end), final part includes titleDuration
    bool contains(double t, double duration) const;
  };
  std::optional<Part> part;  // only for a part-local input of a multipart title
  bool refreshOnWake = false;
  // A reader can run out of retries while the player is seeking. Its end
  // of input is then a failure, even if the player reports a restart.
  struct SegmentRetry {
    explicit SegmentRetry(double seconds) : seconds(seconds) {}
    const double seconds;
    std::atomic<double> expiredAt{0};  // steady clock, seconds
  };
  std::shared_ptr<const SegmentRetry> segmentRetry;
  uint64_t retryToken = 0;  // the player's retry, carried through a deferred load
  std::shared_ptr<const TitleTimeline> timeline;
  uint16_t tunnelPort = 0;  // this input's loopback CONNECT listener, if needed
  bool renewable = false;
  StreamPreview preview;
  bool fromKeyframe = false;  // start at the keyframe before `start`, not exactly there

  // Keep background reads small and within the site's limit. Zero uses
  // the usual reader for files and other streams.
  int backgroundBytes() const {
    if (!renewable) return 0;
    constexpr int limit = 32 * 1024;
    return source.requestBytes > 0 ? std::min(limit, source.requestBytes) : limit;
  }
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
  bool chat = false;  // Relay has the chat that goes with it (chat_log.h)
  // The caller's name for this request, echoed by the status while it is
  // what is open.
  std::string tag;
  // What remotes may see instead of a private playback address.
  // Empty: report the requested path as usual.
  std::string reportPath;
  // When present, path still identifies the original request, whichever
  // address is playing. Shared with the menu; never copied per frame.
  std::shared_ptr<const StreamQualities> qualities;
  bool audioFallback = false;
  bool hardwareOnly = false;  // on the headset, play only through its decoder
  std::shared_ptr<const MovieTvPlayback> movie;
  std::optional<InitialTracks> tracks;
  // Markers for a link belong to the title, across quality and URL changes.
  std::shared_ptr<const TitleTimeline> timeline;
  // A negotiated input instead of static qualities. Its tracks belong to
  // the input. The session releases the initial input when it switches.
  std::shared_ptr<const StreamOpen> stream;
  // Only when opened from a Relay video card.
  std::shared_ptr<const RelayAbout> relayAbout;
};
