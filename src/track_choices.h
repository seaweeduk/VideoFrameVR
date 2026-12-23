// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <string>
#include <vector>

struct Track;

// A track as it can be recognised on another open. A track number only
// identifies it in the player that has it open now.
struct TrackChoice {
  enum class Source { Embedded, External, Off };
  Source source = Source::Embedded;
  std::string lang, codec, title;
  bool forced = false, commentary = false;
  // Older choices lack these flags. An unknown flag can't break a tie.
  std::optional<bool> hearingImpaired, visualImpaired;
  int channels = 0;
  // Only for a subtitle opened by hand, which discovery might not find.
  std::string file;

  static TrackChoice describe(const Track& track);
  bool matches(const TrackChoice& candidate) const;
  const Track* match(const std::vector<Track>& tracks, const char* type) const;
};

// Missing means leave this track to the player, not switch it off.
struct TrackChoices {
  std::optional<TrackChoice> audio, subtitle;

  bool empty() const { return !audio && !subtitle; }
  void merge(const TrackChoices& later) {
    if (later.audio) audio = later.audio;
    if (later.subtitle) subtitle = later.subtitle;
  }
};

std::string trackChoicesJson(const TrackChoices& choices);
TrackChoices parseTrackChoices(const std::string& text);
