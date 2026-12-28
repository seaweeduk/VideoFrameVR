// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "video_player.h"
#include "range_fingerprint.h"

#include <mpv/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr uint64_t kLandingReply = uint64_t(1) << 44;
constexpr uint64_t kEndReply = uint64_t(1) << 45;
// Allow for frame rounding and the time between restart and the async read.
// A previous keyframe or segment is not an exact landing.
constexpr double kLandingTolerance = 0.25;

bool covers(const PlayerLoad& input, double t) {
  return !input.part || input.part->contains(t, input.titleDuration);
}

// Server files are specific to this input. Keep the user's own files,
// including their selection unless the replacement selects a server track.
void keepUserFiles(const InitialTracks& old, InitialTracks& next) {
  const bool selected = next.subtitleIndex ||
      std::any_of(next.external.begin(), next.external.end(), [](const SubtitleFile& sub) {
        return sub.selected;
      });
  for (const auto& sub : old.external) {
    if (!sub.streamId.empty() || !sub.searchId.empty()) continue;
    // An explicit selection in the new load wins, including Off.
    if (std::any_of(next.external.begin(), next.external.end(), [&](const SubtitleFile& other) {
          return other.streamId.empty() && other.url == sub.url;
        })) continue;
    next.external.push_back(sub);
    if (selected) next.external.back().selected = false;
  }
}

}  // namespace

const InitialTracks* VideoPlayer::currentTracks() const {
  const PlayerLoad* input = sleep_.deferredLoad();
  if (!input && !postponed() && !sleep_.deferred()) input = &file_;
  return input && input->tracks ? &*input->tracks : nullptr;
}

bool VideoPlayer::needsPart(double position) const {
  return !covers(file_, position);
}

double VideoPlayer::titleTime(double local) const {
  if (file_.part) return std::clamp(local + inputBegin(), inputBegin(), file_.part->end);
  return file_.titleDuration > 0 ? std::clamp(local, 0.0, file_.titleDuration) : local;
}

double VideoPlayer::restartPosition() const {
  if (const auto* later = sleep_.deferredLoad()) return later->start.value_or(0);
  if (!sleep_.awake()) return sleep_.position();
  if (demand_) return demand_->position;
  const double base = landing_ ? landing_->target : decoderRefused() ? refusedAt_ : lastPosition_;
  const double t = std::max(0.0, seeks_.destination(base));
  return file_.titleDuration > 0 ? std::min(file_.titleDuration, t) : t;
}

bool VideoPlayer::seeking() const {
  if (failed()) return false;
  return seeks_.busy() || landing_ || demand_ ||
         (!sleep_.awake() && !lastFileOnly() && needsPart(sleep_.position()));
}

std::optional<VideoPlayer::Refresh> VideoPlayer::streamRefresh() const {
  if (!demand_) return {};
  return demand_->refresh;
}

void VideoPlayer::requestStream(Refresh::Reason reason, double position, uint64_t retry) {
  if (demand_ && demand_->refresh.reason == reason && demand_->retryToken == retry) {
    demand_->position = position;
    return;
  }
  demand_ = Demand{{++nextToken_, reason}, position, retry};
  landing_.reset();
  seeks_.reset();
  playback_.endReached = false;
  // Hold the old input at a crossing, without turning that pause into
  // the user's choice. The new input starts with their latest choice.
  if (sleep_.awake() && current_ && !failed()) command("set pause yes");
}

VideoPlayer::Replace VideoPlayer::replaceStream(const PlayerLoad& next,
                                               std::optional<uint64_t> refreshToken) {
  if (demand_ ? demand_->refresh.token != refreshToken : refreshToken.has_value()) return Replace::Stale;
  if (sleep_.deferredLoad()) return Replace::Wait;
  if (postponed() || sleep_.deferred() || path().empty()) return Replace::Stale;
  if (!sleep_.active() || sleep_.waking() || (export_.close_pending && !sleep_.released()))
    return Replace::Wait;
  if (!sleep_.awake() && !demand_) return Replace::Wait;

  const double target = restartPosition();
  if (!covers(next, target)) return Replace::Stale;
  PlayerLoad input = next;
  input.start = target;
  input.paused = !sleep_.awake() ? sleep_.paused() : file_.paused;
  input.retryToken = demand_ ? demand_->retryToken : 0;
  const bool recovery = demand_ && demand_->refresh.reason == Refresh::Reason::MissedSeek;
  if (file_.tracks) {
    if (!input.tracks) input.tracks.emplace();
    keepUserFiles(*file_.tracks, *input.tracks);
  }
  load(input);
  if (landing_) landing_->recovery = recovery;
  return Replace::Started;
}

void VideoPlayer::failRefresh(uint64_t token, PlaybackFailure failure) {
  if (!demand_ || token != demand_->refresh.token) return;
  lastPosition_ = restartPosition();
  demand_.reset();
  playback_.endReached = false;
  if (sleep_.released()) sleep_.cancel();
  failOpening(failure);
  command("stop");
}

bool VideoPlayer::retryPending(uint64_t token) const {
  if (const auto* later = sleep_.deferredLoad()) return later->retryToken == token;
  return demand_ && demand_->retryToken == token;
}

uint64_t VideoPlayer::reopen(double start, bool afterFree) {
  const uint64_t token = ++nextToken_;
  if (decoderRefused()) start = restartPosition();
  if (file_.refreshOnWake || needsPart(start)) {
    requestStream(afterFree ? Refresh::Reason::AfterFree : Refresh::Reason::AfterUnload, start, token);
    // The refusal was handled. Nothing from the stopped decoder can
    // become a first picture or a second failure while we wait.
    current_ = false;
    if (sleep_.waking()) sleep_.cancel();
    failure_ = Failure::None;
  } else {
    PlayerLoad again = file_;
    again.retryToken = token;
    if (!again.live) again.start = start;
    again.fromKeyframe = false;
    if (!failed()) again.paused = playback_.paused;
    reload(again);
  }
  return token;
}

void VideoPlayer::observePosition(double local) {
  if (!sleep_.awake() || demand_ || landing_ || (providerInput() && (!current_ || failed()))) return;
  // mpv puts a link's seek that got no data at the end. Its place is still
  // where it was going (endedEarly()).
  if (isHttpLink(file_.source.path) && !providerInput() && !live_.on() && playback_.duration > 0 &&
      local >= playback_.duration && seeks_.destination(lastPosition_) + 30 < local)
    return;
  playback_.position = titleTime(local);
  if (Loaded* file = loaded()) file->positionKnown = current_;
  if (current_) {
    if (!providerInput() || videoRestarted()) lastPosition_ = playback_.position;
    live_.moved(playback_.position);
  }
  updateTimedChapter();
  if (file_.titleDuration <= 0) edge_.grow(playback_.duration, playback_.position, current_);
}

// The observer has no playlist entry id. Confirm EOF against this load
// and invalidate the read on a seek, even a seek back into the same file.
void VideoPlayer::checkEnd(bool reached) {
  if (!providerInput()) return observeEnd(reached);
  if (!current_ || !loaded() || failed() || demand_ || !sleep_.awake()) return;
  if (!reached) {
    loaded()->endReply.reset();
    return observeEnd(false);
  }
  if (loaded()->endReply || playback_.endReached) return;
  const uint64_t reply = kEndReply + ++nextToken_;
  if (mpv_get_property_async(mpv_, reply, "eof-reached", MPV_FORMAT_FLAG) >= 0)
    loaded()->endReply = reply;
  else
    failOpening(Failure::Error);
}

void VideoPlayer::observeEnd(bool reached) {
  if (!providerInput()) {
    playback_.endReached = reached;
    return;
  }
  if (!current_ || !loaded() || failed() || demand_ || !sleep_.awake()) return;
  loaded()->atEnd = reached;
  if (!reached) playback_.endReached = false;
}

// Run after the whole event batch, including any read error masquerading
// as EOF, but before the session counts a play or checks for Next.
void VideoPlayer::finishPart() {
  if (!loaded() || !loaded()->atEnd || !videoRestarted() || !current_ || failed() ||
      seeking() || !sleep_.awake() || !positionKnown()) return;
  const double end = file_.part ? file_.part->end : file_.titleDuration;
  // Hold the final HLS frame while paused. Play asks again before we finish.
  if (file_.refreshOnWake && end == file_.titleDuration && (file_.paused || loaded()->endReply)) return;
  loaded()->atEnd = false;
  if (end > 0 && lastPosition_ + 1.0 < end) {
    std::fprintf(stderr, "Playback failed: stream ended before the expected duration\n");
    failOpening(Failure::Error);
  } else if (file_.part && (end < file_.titleDuration || repeat_)) {
    requestStream(Refresh::Reason::Part, end < file_.titleDuration ? end : 0.0);
    demand_->refresh.partEnded = end < file_.titleDuration;
  } else if (!file_.refreshOnWake || !repeat_) {  // mpv loops a whole input itself
    playback_.endReached = true;
    playback_.paused = true;
  }
}

void VideoPlayer::checkLanding() {
  if (!landing_ || landing_->stage == Landing::Stage::Reading || failed()) return;
  landing_->stage = Landing::Stage::Reading;
  landing_->reply = kLandingReply + ++nextToken_;
  if (mpv_get_property_async(mpv_, landing_->reply, "time-pos", MPV_FORMAT_DOUBLE) < 0)
    missedLanding();
}

void VideoPlayer::landed(const mpv_event* ev) {
  if (!landing_ || landing_->stage != Landing::Stage::Reading || landing_->reply != ev->reply_userdata ||
      !current_ || failed()) return;
  const auto* prop = static_cast<mpv_event_property*>(ev->data);
  if (ev->error < 0 || prop->format != MPV_FORMAT_DOUBLE) return missedLanding();
  const double local = *static_cast<double*>(prop->data);
  if (!std::isfinite(local) || std::abs(local + inputBegin() - landing_->target) > kLandingTolerance)
    return missedLanding();
  landing_.reset();
  observePosition(local);
  // An exact HLS seek can reach EOF without an observer notification.
  if (!loading() && !seeking() && !file_.paused) checkEnd(true);
  framePending_ = true;
}

void VideoPlayer::missedLanding() {
  const auto check = *landing_;
  landing_.reset();
  // A newer command is already going elsewhere.
  if (failed()) return;
  if (seeks_.busy()) {
    framePending_ = true;
    return;
  }
  if (!check.recovery) {
    requestStream(Refresh::Reason::MissedSeek, check.target);
    return;
  }
  std::fprintf(stderr, "Playback failed: the new stream missed the requested position\n");
  command("stop");
  failOpening(Failure::Error);
}
