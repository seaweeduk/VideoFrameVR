// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "player_sleep.h"
#include "playback_state.h"
#include "video_export.h"

#include <mpv/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>

namespace {

// Replies carry these plus the load's number (VideoPlayer's own use other bits).
constexpr uint64_t kSleepVideoReply = uint64_t(1) << 35;
constexpr uint64_t kWakeVideoReply = uint64_t(1) << 36;

double nowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int setPause(mpv_handle* mpv, bool paused) {
  const char* text = paused ? "yes" : "no";
  return mpv_set_property_async(mpv, 0, "pause", MPV_FORMAT_STRING, &text);
}

}  // namespace

bool PlayerSleep::togglePause(PlaybackState& shown) {
  return setPaused(!sleepPaused_, shown);
}

bool PlayerSleep::setPaused(bool paused, PlaybackState& shown) {
  if (holdsPause()) {
    sleepPaused_ = paused;
    shown.paused = sleepPaused_;
    return true;
  }
  return false;
}

bool PlayerSleep::seek(const SeekQueue::SeekRequest& request, PlaybackState& shown) {
  if (videoSleep_ != VideoSleep::Awake) {
    sleepPosition_ = request.absolute ? request.amount : sleepPosition_ + request.amount;
    sleepPosition_ = std::max(0.0, sleepPosition_);
    if (shown.duration > 0) sleepPosition_ = std::min(sleepPosition_, shown.duration);
    shown.position = sleepPosition_;
    sleepSeekChanged_ = true;
    return true;
  }
  return false;
}

bool PlayerSleep::save(const PlaybackState& playback, double destination, ResumeAt resumeAt) {
  sleepTrack_ = "auto";
  bool selected = false;
  for (const auto& track : playback.tracks)
    if (track.type == "video" && track.selected) {
      sleepTrack_ = std::to_string(track.id);
      selected = true;
    }
  if (!selected) return false;
  resumeAt_ = resumeAt;
  sleepPosition_ = destination;
  sleepPosition_ = std::max(0.0, sleepPosition_);
  if (playback.duration > 0) sleepPosition_ = std::min(sleepPosition_, playback.duration);
  sleepPaused_ = playback.paused;
  return true;
}

int PlayerSleep::close(uint64_t load) {
  export_.close_pending = 1;
  export_.buffers_released = 0;
  setPause(mpv_, true);
  const char* no = "no";
  const int ret = mpv_set_property_async(mpv_, kSleepVideoReply + load,
                                        "vid", MPV_FORMAT_STRING, &no);
  release_ = ret >= 0 ? Release::Sent : Release::Unsent;
  if (ret < 0) return ret;
  videoSleep_ = VideoSleep::Closing;
  sleepActionAt_ = nowSeconds();
  return ret;
}

void PlayerSleep::fail(uint64_t load) {
  export_.close_pending = 1;
  export_.buffers_released = 0;
  const char* no = "no";
  release_ = mpv_set_property_async(mpv_, kSleepVideoReply + load, "vid", MPV_FORMAT_STRING, &no) >= 0
                 ? Release::Sent
                 : Release::Unsent;
  setPause(mpv_, true);
  videoSleep_ = VideoSleep::Closed;
}

int PlayerSleep::open(uint64_t load) {
  export_.close_pending = 0;
  const char* track = sleepTrack_.c_str();
  const int ret = mpv_set_property_async(mpv_, kWakeVideoReply + load,
                                        "vid", MPV_FORMAT_STRING, &track);
  if (ret < 0) return ret;
  videoSleep_ = VideoSleep::Opening;
  sleepActionAt_ = nowSeconds();
  resumePicture_ = ResumePicture::Waiting;
  return ret;
}

void PlayerSleep::resumeSeekSent(uint64_t seek) {
  videoSleep_ = VideoSleep::Seeking;
  sleepActionAt_ = nowSeconds();
  resumeSeek_ = seek;
  sleepSeekChanged_ = false;
  resumeRestarted_ = false;
  resumePicture_ = ResumePicture::Waiting;
}

void PlayerSleep::resumed() {
  videoSleep_ = VideoSleep::Awake;
  setPause(mpv_, sleepPaused_);
  std::printf("Video decoder resumed at the saved position\n");
}

void PlayerSleep::cancel() {
  postponed_ = NoAction{};
  videoSleep_ = VideoSleep::Awake;
  if (released()) export_.close_pending = 0;
  resumeSeek_ = 0;
  if (visibility_ == Visibility::Held) visibility_ = Visibility::Grace;
}

void PlayerSleep::updateVisibility(bool running, bool visible, bool ready, const PlaybackState& playback) {
  if (visible) {
    if (visibility_ == Visibility::Visible) return;
    const bool resume = visibility_ == Visibility::Held && !sleepPaused_ && ready;
    if (resume && setPause(mpv_, false) < 0) return;
    std::printf("Video visible after %.0f ms, resume=%d\n", (nowSeconds() - *hiddenSince_) * 1000, resume);
    visibility_ = Visibility::Visible;
    hiddenSince_.reset();
    return;
  }

  if (visibility_ == Visibility::Visible) {
    hiddenSince_ = nowSeconds();
    visibility_ = Visibility::Grace;
    std::printf("Video hidden\n");
  }
  if (!running) {
    if (visibility_ != Visibility::Stopped)
      std::printf("Video session stopped after %.0f ms hidden\n", (nowSeconds() - *hiddenSince_) * 1000);
    visibility_ = Visibility::Stopped;
    return;
  }
  if (visibility_ == Visibility::Stopped) visibility_ = Visibility::Grace;
  if (visibility_ != Visibility::Grace || !awake() || !ready) return;
  const double elapsed = nowSeconds() - *hiddenSince_;
  if (elapsed < 1.0) return;
  if (!playback.paused && setPause(mpv_, true) < 0) return;
  sleepPaused_ = playback.paused;
  visibility_ = Visibility::Held;
  std::printf("Video held after %.0f ms hidden, already paused=%d\n", elapsed * 1000, sleepPaused_);
}

void PlayerSleep::setActive(bool active) {
  if (active && !presentationActive_) sleepActionAt_ = nowSeconds();
  presentationActive_ = active;
}

bool PlayerSleep::timedOut() const {
  // A released track can wait for a new input. No decoder operation
  // is pending until open() starts the next timed step.
  if (videoSleep_ == VideoSleep::Closed && released()) return false;
  return videoSleep_ != VideoSleep::Awake && nowSeconds() - sleepActionAt_ > 10;
}

PlayerSleep::Reply PlayerSleep::reply(uint64_t userdata, int error, uint64_t load) {
  if (userdata == kSleepVideoReply + load && export_.close_pending) {
    // Refused: to be sent again. A late reply to an earlier close, after
    // this one was answered, changes nothing.
    if (error < 0) {
      if (release_ == Release::Sent) release_ = Release::Unsent;
      std::fprintf(stderr, "Video track could not sleep: %s\n", mpv_error_string(error));
      videoSleep_ = VideoSleep::Closed;
      return Reply::CloseFailed;
    } else {
      if (release_ != Release::Released) release_ = Release::Replied;
      videoSleep_ = VideoSleep::Closed;
      std::printf("Video track closed while the session is hidden\n");
      return Reply::Closed;
    }
  } else if (userdata == kWakeVideoReply + load &&
             videoSleep_ == VideoSleep::Opening) {
    return error < 0 ? Reply::OpenFailed : Reply::Opened;
  }
  return Reply::None;
}

void PlayerSleep::restarted(uint64_t seek) {
  if (videoSleep_ == VideoSleep::Seeking && seek == resumeSeek_) {
    resumeRestarted_ = true;
  }
}

bool PlayerSleep::holdsPicture(bool seekStarted) const {
  return videoSleep_ == VideoSleep::Seeking && !seekStarted && !resumeRestarted_;
}

void PlayerSleep::frameRendered(uint64_t seek, bool seekStarted, bool newFrame) {
  if (videoSleep_ == VideoSleep::Seeking && seek == resumeSeek_ &&
      (seekStarted || resumeRestarted_) && newFrame && resumePicture_ == ResumePicture::Waiting)
    resumePicture_ = ResumePicture::Rendered;
}

void PlayerSleep::pictureShown() {
  if (videoSleep_ == VideoSleep::Seeking && resumePicture_ == ResumePicture::Rendered)
    resumePicture_ = ResumePicture::Shown;
}

bool PlayerSleep::closeUnsent() const { return export_.close_pending && release_ == Release::Unsent; }

bool PlayerSleep::setReleased(bool released) {
  if (released) release_ = Release::Released;
  return released;
}

void PlayerSleep::deferLoad(const PlayerLoad& request) {
  postponed_ = LoadLater{request};
  postponedAt_ = nowSeconds();
}

void PlayerSleep::deferStop() {
  postponed_ = StopLater{};
  postponedAt_ = nowSeconds();
}

PlayerSleep::Postponed PlayerSleep::takeDeferred() { return std::exchange(postponed_, NoAction{}); }

bool PlayerSleep::giveUpDeferred() {
  if (nowSeconds() - postponedAt_ <= 10) return false;
  postponed_ = NoAction{};
  return true;
}
