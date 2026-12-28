// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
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
  // How many of the file's own tracks were like this one, itself included,
  // and which of them it was: all that tells them apart.
  int alike = 1, place = 0;
  // Made in the video before this one: without that very track, the closest
  // in its language and of its kind will do. Not saved.
  bool fromLastVideo = false;

  // One of `tracks`.
  static TrackChoice describe(const Track& track, const std::vector<Track>& tracks);
  bool matches(const TrackChoice& candidate) const;
  const Track* match(const std::vector<Track>& tracks, const char* type) const;

  // From the tracks that match, in the file's order: which one was chosen.
  // None if there are several and not as many as then.
  template <class T>
  const T* among(const std::vector<const T*>& matching) const {
    if (matching.size() == 1) return matching[0];
    return matching.size() == static_cast<size_t>(alike) ? matching[place] : nullptr;
  }
  template <class T>
  void keepPlace(const T& track, const std::vector<const T*>& matching) {
    const auto it = std::find(matching.begin(), matching.end(), &track);
    if (source != Source::Embedded || it == matching.end()) return;
    alike = static_cast<int>(matching.size());
    place = static_cast<int>(it - matching.begin());
  }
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
