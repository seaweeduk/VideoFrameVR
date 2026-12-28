// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "video_format.h"
#include "video_memory.h"  // KeyColour, BarsCheck

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <variant>

struct AVFrame;

// Looks at a few keyframes of a video, once, on a worker thread with its own
// demuxer, for one of four things. Never on the render loop. Main thread only.
//
// A green screen, so that passthrough can switch itself on (autoPassthrough(),
// see_through.h): keyframes spread through the video (20, 40, 60 and 80 %:
// intros often have no green), shrunk in YUV, are searched for a keying green
// in each eye: saturated and of one hue (shading changes its strength, not its
// hue), covering much of the picture, along its top and sides, the same in
// both eyes and in every sample. Natural greens (grass, leaves) are far duller
// and never come near. It errs towards missing: at most one sample may fail,
// and two failures end the check early, so most videos cost two keyframes
// (about 6 s of two low-priority threads on the Frame for 8K).
//
// With it, in its first two samples, a software-filled background (the fill
// check, for the background key's Automatic): in each eye (a fisheye's
// circle), its most common exact colour covers much of the picture and most
// of its top and of both its upper corners, the same in both eyes and both
// samples. Only saturated colours: black, grey and white are too often a real
// room or a border. Looking costs next to nothing beside a decode, and
// adds none. A fill found ends the check after those two (its colour key
// wins over the green keyer: green fills look like green screens too).
//
// A packed mask's second layer (SLR's layered masks, VideoSettings::
// maskLayersFound): a saturated blue, with neither red nor green, in both
// eyes' masks. Older masks never have it: red ones only bleed a little blue
// at their edges, and white ones have as much red and green as blue. The
// first keyframe that has it ends the check (layered videos so far show it
// by a quarter of the way in); one without looks at six. A layer that first
// shows later is found while the video plays (MaskProbe).
//
// Two views, where a format was guessed from the frame's size alone
// (FormatGuess::bySize): a flat 2:1 or square video isn't 3D. Keyframes at
// 20, 35, 50, 65 and 80 %, none from the intro or the credits, have their
// luma shrunk to 32 x 16 per eye. A sample's eyes are alike when both have
// picture and both their plain correlation and that of how their brightness
// changes along the rows (down the columns, one above the other) are high.
// A dark or plain card has no picture; one with a title on bands of colour,
// or a vignette, fails the second test. Three samples alike make two views,
// three that aren't make it flat, so most videos cost three keyframes.
// Neither (keyframes that couldn't be read) is no answer.
//
// Bars (bars_check.h), for a flat mono video (PictureBars): up to eight
// keyframes spread evenly from 20 to 80 %, their luma read as decoded, at
// full size: the edge has to be exact. Two that agree on bars are the
// answer, so a video with bars usually costs two or three keyframes, and
// one without costs eight, once. Fewer than three read is no answer.
class VideoCheck {
 public:
  enum class Kind { GreenScreen, MaskLayers, EyesAlike, Bars };
  // Stored with each result: a newer check runs again on videos the older
  // one looked at.
  static constexpr int kGreenVersion = 1;
  static constexpr int kFillVersion = 1;
  static constexpr int kLayersVersion = 1;
  static constexpr int kBarsVersion = 2;

  VideoCheck() = default;
  VideoCheck(const VideoCheck&) = delete;
  VideoCheck& operator=(const VideoCheck&) = delete;
  ~VideoCheck();

  // Checks this video (a local file or a remote one), replacing a check in progress.
  void start(const std::string& path, const VideoFormat& format, Kind kind, int requestBytes = 0);
  // Each kind's answer. A green screen check's holds the fill check's
  // answer too, and the fill's colour as the key compares it (display RGB
  // of the frame).
  struct Green {
    bool found = false;
    bool fillFound = false;
    KeyColour fillColour;
  };
  struct Layers {
    bool found = false;
  };
  struct Eyes {
    bool alike = false;  // two views, in the eyes of the format given to start()
  };
  // The bars check's: BarsCheck, with its version.
  // Unanswered (std::monostate): the video couldn't be read, or not in time
  // (it runs again next time).
  using Answer = std::variant<std::monostate, Green, Layers, Eyes, BarsCheck>;
  // A finished check, once: its video, what it looked for and its answer.
  struct Result {
    std::string path;
    Kind kind = Kind::GreenScreen;
    Answer answer;
  };
  bool result(Result& out);

 private:
  struct Job {
    std::string path;
    VideoFormat format;
    Kind kind = Kind::GreenScreen;
    uint64_t generation = 0;
    int requestBytes = 0;
  };
  void work();

  std::thread worker_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool quit_ = false;
  std::optional<Job> job_;        // to do
  std::atomic<uint64_t> generation_{0};  // of the latest start(); a newer one cancels
  std::optional<Result> result_;  // finished, not taken yet
};

// A photo's format, unless one was chosen by hand: the guess from its name
// and its upright size, but flat where that rests on the size alone and the
// eyes in the decoded `frame` aren't alike.
VideoFormat photoFormat(const std::string& path, const AVFrame* frame, int width, int height);
