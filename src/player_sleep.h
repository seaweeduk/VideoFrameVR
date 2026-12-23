// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "open_request.h"
#include "seek_queue.h"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>

struct PlaybackState;
struct mpv_handle;
struct video_export;

// While hidden, keep the decoder and pause only after a grace period.
// When the session stops, VideoPlayer closes the video track (vid=no),
// so the decoder lets go of its memory, and opens it again where it was,
// paused or playing as it was, once the session shows: with the track
// selected before, a seek to the saved position (to its keyframe if it
// plays on), and the resume done once that seek's first picture is shown.
// Meanwhile pause commands and seeks change what it restores. A load() or
// stop() asked while the closed decoder still holds its buffers waits for
// them.
//
// This holds the sleep's state, sends its vid and pause properties and
// follows mpv's replies to them, and sets video_export's close_pending.
// VideoPlayer drives it and does what goes with each step to its frames,
// seeks and loading state. Same thread as VideoPlayer.
class PlayerSleep {
 public:
  explicit PlayerSleep(video_export& exp) : export_(exp) {}
  void init(mpv_handle* mpv) { mpv_ = mpv; }

  bool awake() const { return videoSleep_ == VideoSleep::Awake; }
  // The resume's seek is on its way, or its picture not yet shown.
  bool resumeSeeking() const { return videoSleep_ == VideoSleep::Seeking; }
  // The pause it restores.
  bool paused() const { return sleepPaused_; }
  double position() const { return sleepPosition_; }

  // Asleep, pause commands and seeks change what it restores, and `shown`:
  // true if it took the command.
  bool togglePause(PlaybackState& shown);
  bool setPaused(bool paused, PlaybackState& shown);
  bool seek(const SeekQueue::SeekRequest& request, PlaybackState& shown);

  // Decide before closing the track: time spent asleep can make a stream
  // that was playing live look rewound.
  enum class ResumeAt { Position, Live };
  ResumeAt resumeAt() const { return resumeAt_; }
  // False if no video track is selected.
  bool save(const PlaybackState& playback, double destination, ResumeAt resumeAt);
  // The track closes (vid=no, paused). mpv's error if it couldn't be asked.
  int close(uint64_t load);
  // ... and stays closed, after a step of the resume failed.
  void fail(uint64_t load);
  // The track opens again; mpv's error if it couldn't be asked.
  int open(uint64_t load);
  // The resume's seek went out as number `seek`: wait for its picture.
  void resumeSeekSent(uint64_t seek);
  // A seek asked for while asleep since the resume's seek went.
  bool seekChanged() const { return sleepSeekChanged_; }
  // The resume is done: playing or paused as before.
  void resumed();
  // Another file, or none: awake, and nothing waits.
  void cancel();

  // Hold playback without closing the track. As with a closed track, pause
  // commands change what we restore, not mpv's temporary pause.
  void updateVisibility(bool running, bool visible, bool ready, const PlaybackState& playback);
  bool holdsPause() const { return !awake() || visibility_ == Visibility::Held; }
  bool stopped() const { return visibility_ == Visibility::Stopped; }
  void setActive(bool active);
  bool active() const { return presentationActive_; }
  // The track is opening again, or its resume's seek is under way.
  bool waking() const { return videoSleep_ == VideoSleep::Opening || videoSleep_ == VideoSleep::Seeking; }
  // A step of the sleep or resume took too long.
  bool timedOut() const;
  bool shown() const { return videoSleep_ == VideoSleep::Closed; }
  bool hidden() const { return stopped() && awake(); }

  // mpv's reply to setting a property.
  enum class Reply { None, Closed, CloseFailed, Opened, OpenFailed };
  Reply reply(uint64_t userdata, int error, uint64_t load);
  // The resume's seek, by number: its playback restart, its first new
  // frame rendered, and that frame shown.
  void restarted(uint64_t seek);
  // While its seek has neither started nor restarted, its picture waits
  // queued in mpv (VideoPlayer::render).
  bool holdsPicture(bool seekStarted) const;
  void frameRendered(uint64_t seek, bool seekStarted, bool newFrame);
  void pictureShown();
  // The resume's picture is shown: it can finish.
  bool resumeShown() const {
    return videoSleep_ == VideoSleep::Seeking && resumeRestarted_ &&
           resumePicture_ == ResumePicture::Shown;
  }

  // The closed decoder's release (VideoPlayer::videoReleaseComplete):
  // mpv answered vid=no, then the frames and its session went back.
  bool closeUnsent() const;
  bool closeReplied() const { return release_ == Release::Replied || release_ == Release::Released; }
  bool released() const { return release_ == Release::Released; }
  bool setReleased(bool released);

  // A load() or stop() waiting for the release.
  void deferLoad(const PlayerLoad& request);
  void deferStop();
  struct NoAction {};
  struct LoadLater {
    PlayerLoad request;
  };
  struct StopLater {};
  using Postponed = std::variant<NoAction, LoadLater, StopLater>;
  bool deferred() const { return !std::holds_alternative<NoAction>(postponed_); }
  const PlayerLoad* deferredLoad() const {
    const auto* load = std::get_if<LoadLater>(&postponed_);
    return load ? &load->request : nullptr;
  }
  Postponed takeDeferred();
  // It waited too long: dropped.
  bool giveUpDeferred();

 private:
  video_export& export_;
  mpv_handle* mpv_ = nullptr;
  enum class VideoSleep { Awake, Closing, Closed, Opening, Seeking };
  VideoSleep videoSleep_ = VideoSleep::Awake;
  // The closed decoder's (close_pending): vid=no not sent (or refused), sent,
  // answered, then its frames and session gone back.
  enum class Release { Unsent, Sent, Replied, Released };
  Release release_ = Release::Unsent;
  // Seeking: the resume's picture, waited for, rendered, then shown.
  enum class ResumePicture { Waiting, Rendered, Shown };
  ResumePicture resumePicture_ = ResumePicture::Waiting;
  Postponed postponed_;
  double postponedAt_ = 0;  // ... when it was
  enum class Visibility { Visible, Grace, Held, Stopped };
  Visibility visibility_ = Visibility::Visible;
  std::optional<double> hiddenSince_;  // seconds, steady clock: the session hidden since
  ResumeAt resumeAt_ = ResumeAt::Position;
  double sleepPosition_ = 0;
  double sleepActionAt_ = 0;
  bool sleepPaused_ = false;
  bool presentationActive_ = true;
  uint64_t resumeSeek_ = 0;
  bool sleepSeekChanged_ = false;
  bool resumeRestarted_ = false;
  std::string sleepTrack_ = "auto";
};
