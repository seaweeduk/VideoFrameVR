// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"
#include "open_request.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

// One selectable file. The reference stays with the worker's result list;
// it is neither a player locator nor an id a menu command can supply.
struct SubtitleHit {
  std::string reference, name, language, codec;
  bool forced = false, hearingImpaired = false, hashMatch = false;
  double fps = 0;
  std::string sourceKey;  // correlate a server pick with its newly issued stream
};

struct SubtitleSearch {
  using Cancel = MovieTvBrowse::Cancel;
  enum class Source { Server, Direct };
  // A provider failure must not sign the viewer out of the media server.
  enum class Error { Unavailable, Denied, Expired, Quota, Failed };
  template <typename T>
  using Result = std::variant<T, Error>;
  using Hits = std::vector<SubtitleHit>;

  // Only the search that issued the references can redeem them. Both
  // calls block on a worker, each in response to a separate viewer action.
  struct Matches {
    std::shared_ptr<const Hits> hits;
    std::function<Result<SubtitleFile>(size_t index, Cancel)> fetch;
  };
  MovieTvAbilities::Subtitles native = MovieTvAbilities::Subtitles::None;
  bool direct = false, directFallbackOnly = false;
  std::function<Result<Matches>(Source, const std::string& part, const std::string& language, Cancel)> find;
};

// The direct client gets the playing kind and one public id (zero means
// absent), never a media server, title, filename or private item identifier.
struct DirectSubtitles {
  SubtitleSearch::Result<SubtitleSearch::Hits> (*find)(
      MovieTvItem::Type type, uint64_t imdb, uint64_t tmdb, const std::string& language,
      SubtitleSearch::Cancel) = nullptr;
  SubtitleSearch::Result<SubtitleFile> (*fetch)(uint64_t fileId, SubtitleSearch::Cancel) = nullptr;
};
