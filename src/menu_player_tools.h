// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_command.h"
#include "playback_state.h"
#include "stream_provider.h"

#include <string>
#include <utility>

std::string stripCodec(std::string s);
inline bool stripLoopSet(const PlaybackState& p) {
  return p.loopStart && p.loopEnd && *p.loopStart != *p.loopEnd;
}

inline bool stripChapters(const PlaybackState& p) {
  return p.chapters.size() > 1 || (!p.chapters.empty() && p.chapters.front().time > 0);
}

// The strip and controller use the same source tracks. Only Direct Play
// exposes the original file's tracks to the player.
inline bool streamTracks(const StreamView& stream) {
  return !stream.playing || stream.playing->mode != StreamMode::DirectPlay;
}

// A selected user file on HLS, excluding a confirmed search result.
// Its player id belongs to this input, not the server.
const Track* streamFileSubtitle(const StreamView& stream, const PlaybackState& playback);

inline MenuCommand changeStream(StreamChange change) {
  MenuCommand c{MenuCommand::ChangeStream};
  c.stream = std::make_shared<const StreamChange>(std::move(change));
  return c;
}

std::string streamTrackName(const StreamTrack& track, size_t number);
std::string changingStreamText(const std::string& target);
