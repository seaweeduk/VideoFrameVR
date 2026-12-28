// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Why a video doesn't play (VideoPlayer::failure()): the opening's, cleared
// by the next one. A failure keeps the weightiest reason told of it, the
// last of these: the last file not closing in time (the load goes on if it
// closes after all); an error that tells no more; the network's or the
// server's answer, or what arrived; the hardware decoder refusing the video;
// its image not fitting in GPU memory.
enum class PlaybackFailure {
  None,
  CloseTimedOut,
  Error,
  Unreachable,  // the server wasn't reached: its name not found, nothing answering, timed out
  Refused,      // the server answered with an error: refused, or nothing at that address
  NotVideo,     // what arrived isn't a video: a web page, a sound file, damaged data
  DecoderRefused,
  GpuMemory,
};

// Its name for scripts and other apps (the control socket's status), kept
// as it is: one that tells no more is "other".
inline const char* failureCode(PlaybackFailure failure) {
  switch (failure) {
    case PlaybackFailure::Unreachable: return "unreachable";
    case PlaybackFailure::Refused: return "refused";
    case PlaybackFailure::NotVideo: return "not_video";
    case PlaybackFailure::DecoderRefused: return "decoder_refused";
    case PlaybackFailure::GpuMemory: return "gpu_memory";
    case PlaybackFailure::None: case PlaybackFailure::CloseTimedOut: case PlaybackFailure::Error:
      return "other";
  }
  return "other";
}

// What the notice in place of the picture says while a file opens, or why
// it doesn't play (PlaybackSession::loadingNotice()); the strip says the
// same of a video that failed.
enum class LoadingNotice {
  Loading,
  FreeingDecoder,  // the Frame's decoder, from Steam (decoder_holders.h)
  WaitingForDownload,
  Buffering,
  // Why it doesn't play: shown with a warning.
  PhotoFailed,
  NoGpuMemory,
  DiscEncrypted,
  DecoderBusy,
  PartialDownloadFailed,
  Unreachable,
  Refused,
  NotVideo,
  StreamEnded,  // a live stream with nothing more to play
  PlaybackFailed,
};
bool loadingNoticeWarns(LoadingNotice notice);
const char* loadingNoticeText(LoadingNotice notice);
