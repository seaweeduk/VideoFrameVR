// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_neighbor.h"

#include <algorithm>
#include <numeric>
#include <random>
#include <utility>

namespace {

using Reason = MovieTvError::Reason;
using Source = MovieTvQuery::Source;
constexpr int kWindow = 32;

// Shuffle offsets, not titles. Rebuilding the same permutation on the
// lookup worker lets Previous retrace Next without fetching the whole list
// or sharing mutable history with a cancelled request.
struct Positions {
  std::vector<int> slots;

  bool shuffle(int count, uint64_t seed, std::optional<int> start) {
    // A remote total must not dictate an unbounded allocation.
    if (count < 0 || count > 1'000'000 || (start && (*start < 0 || *start >= count))) return false;
    slots.resize(count);
    std::iota(slots.begin(), slots.end(), 0);
    std::shuffle(slots.begin(), slots.end(), std::mt19937_64(seed));
    if (start) std::rotate(slots.begin(), slots.begin() + rank(*start), slots.end());
    return true;
  }

  int rank(int index) const {
    return slots.empty() ? index : int(std::find(slots.begin(), slots.end(), index) - slots.begin());
  }
  int at(int rank) const { return slots.empty() ? rank : slots[rank]; }
};

int endOf(const MovieTvPage& page) { return page.offset + int(page.items.size()); }

std::optional<int> position(const MovieTvPage& page, const std::string& id) {
  for (int i = 0; i < int(page.items.size()); ++i)
    if (page.items[i].id == id) return page.offset + i;
  return {};
}

// One season's episodes or one show's seasons. Keep the first page, the
// number hint and one moving window, even if finding the id takes a scan.
struct Children {
  const MovieTvBrowse& browse;
  MovieTvBrowse::Cancel cancel;
  MovieTvQuery query;
  MovieTvPage first, hint, window;
  Positions order;

  std::optional<MovieTvError> read(MovieTvPage& page, int offset, int limit) {
    if (cancel) return MovieTvError{Reason::Unreachable};
    auto reply = browse.page(query, offset, limit, cancel);
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    page = std::move(std::get<MovieTvPage>(reply));
    // Don't combine positions across a change to the list.
    if (page.offset != offset || page.total < offset || (offset && page.total != first.total) ||
        page.items.size() > size_t(std::min(limit, page.total - offset)) ||
        (page.items.empty() && offset < page.total))
      return MovieTvError{Reason::InvalidReply};
    return {};
  }

  MovieTvResult<int> find(const std::string& id, int number) {
    if (first.items.empty()) {
      if (auto error = read(first, 0, kWindow)) return *error;
    }
    if (auto index = position(first, id)) return *index;
    if (auto index = position(hint, id)) return *index;
    if (auto index = position(window, id)) return *index;
    const int width = endOf(first);  // server may cap replies below kWindow
    // Centre the guess so a few gaps or a season zero still give us both
    // neighbours. If it misses, search the remaining ranges by id alone.
    if (number > width && width < first.total) {
      const int start = std::max(width, std::min(number - 1 - width / 2, first.total - width));
      if (auto error = read(hint, start, std::min(kWindow, first.total - start))) return *error;
      if (auto index = position(hint, id)) return *index;
    }
    int next = width;
    while (next < first.total) {
      if (next == hint.offset) {
        next = endOf(hint);
        continue;
      }
      const int end = next < hint.offset ? hint.offset : first.total;
      if (auto error = read(window, next, std::min(kWindow, end - next))) return *error;
      if (auto index = position(window, id)) return *index;
      next = endOf(window);
    }
    return MovieTvError{Reason::InvalidReply};
  }

  // Visit the displayed season first, then the other seasons in shuffled
  // order. Only crossing a boundary needs a seasons query.
  std::optional<MovieTvError> arrange(const MovieTvOrder& round) {
    if (!round.seed || !first.total) return {};
    const bool seasons = query.source == Source::Seasons;
    std::optional<int> start;
    if (seasons || query.id == round.season) {
      auto origin = seasons ? find(round.season, 0) : find(round.episode, round.number);
      if (auto* error = std::get_if<MovieTvError>(&origin)) return *error;
      start = std::get<int>(origin);
    }
    if (!order.shuffle(first.total, round.seed ^ std::hash<std::string>{}(query.id), start))
      return MovieTvError{Reason::InvalidReply};
    return {};
  }

  std::optional<MovieTvError> get(int index, MovieTvItem& item, int direction = 0) {
    index = order.at(index);
    for (const auto* page : {&first, &hint, &window}) {
      if (index >= page->offset && index < endOf(*page)) {
        item = page->items[index - page->offset];
        return {};
      }
    }
    // Fetch just the destination episode. For seasons, keep the next ids
    // in the direction of travel in case we have to skip more than one.
    const int width = endOf(first);
    int next = direction < 0 ? std::max(width, index + 1 - width) : index;
    const int end = direction > 0 ? first.total : index + 1;
    do {
      if (auto error = read(window, next, std::min(kWindow, end - next))) return error;
      next = endOf(window);
    } while (next <= index);
    item = window.items[index - window.offset];
    return {};
  }
};

MovieTvResult<std::optional<MovieTvItem>> inPlaylist(const MovieTvBrowse& browse,
                                                     const MovieTvItem& current, int steps,
                                                     MovieTvBrowse::Cancel cancel, const MovieTvOrder& order) {
  const auto& entry = *current.playlist;
  if (entry.position < 0 || current.type == MovieTvItem::Type::Unsupported)
    return MovieTvError{Reason::InvalidReply};
  if (!order.seed && int64_t(entry.position) + steps < 0) return std::nullopt;
  // Check the current occurrence and its neighbour together. If the list
  // was edited during playback, don't guess from a repeated title id.
  const MovieTvQuery query{Source::Playlist, entry.playlist};
  MovieTvPage page;
  std::optional<int> total;
  auto read = [&](int index, int limit) -> std::optional<MovieTvError> {
    if (cancel) return MovieTvError{Reason::Unreachable};
    auto reply = browse.page(query, index, limit, cancel);
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    page = std::get<MovieTvPage>(std::move(reply));
    if (page.offset != index || page.total <= index || (total && *total != page.total) ||
        page.items.empty() || page.items.size() > size_t(std::min(limit, page.total - index)))
      return MovieTvError{Reason::InvalidReply};
    total = page.total;
    return {};
  };
  const int direction = steps < 0 ? -1 : 1;
  int index = entry.position;
  if (auto error = read(!order.seed && steps < 0 ? index - 1 : index, order.seed ? 1 : 2)) return *error;
  if (index >= endOf(page))
    if (auto error = read(index, 1)) return *error;
  const auto& here = page.items[index - page.offset];
  if (here.id != current.id || here.type != current.type || !here.playlist ||
      here.playlist->position != index || here.playlist->playlist != entry.playlist ||
      (!entry.entry.empty() && here.playlist->entry != entry.entry)) return MovieTvError{Reason::InvalidReply};
  Positions positions;
  if (order.seed && !positions.shuffle(page.total, order.seed, order.position))
    return MovieTvError{Reason::InvalidReply};
  int rank = positions.rank(index);
  // Steps count playable occurrences, but offsets count every slot, even
  // an audio track in the middle of a video playlist.
  while (steps) {
    if (cancel) return MovieTvError{Reason::Unreachable};
    rank += direction;
    if (rank < 0 || rank >= page.total) return std::nullopt;
    index = positions.at(rank);
    const bool missing = index < page.offset || index >= endOf(page);
    if (missing && order.seed) {
      if (auto error = read(index, 1)) return *error;
    } else if (missing) {
      int start = direction < 0 ? std::max(0, index + 1 - kWindow) : index;
      const int end = direction < 0 ? index + 1 : page.total;
      do {
        if (auto error = read(start, std::min(kWindow, end - start))) return *error;
        start = endOf(page);
      } while (start <= index);
    }
    const auto& item = page.items[index - page.offset];
    if (!item.playlist || item.playlist->position != index || item.playlist->playlist != entry.playlist)
      return MovieTvError{Reason::InvalidReply};
    if (item.type != MovieTvItem::Type::Unsupported) steps -= direction;
  }
  return page.items[index - page.offset];
}

}  // namespace

MovieTvResult<std::optional<MovieTvItem>> movieTvNeighbor(const MovieTvBrowse& browse,
                                                         const MovieTvItem& episode,
                                                         std::optional<MovieTvEpisodeList>& list, int steps,
                                                         MovieTvBrowse::Cancel cancel, const MovieTvOrder& order) {
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (browse.page && episode.playlist) return inPlaylist(browse, episode, steps, cancel, order);
  if (!browse.page || episode.type != MovieTvItem::Type::Episode || episode.id.empty() ||
      episode.seasonId.empty() || episode.showId.empty())
    return MovieTvError{Reason::InvalidReply};
  if (!list) list = MovieTvEpisodeList{episode.showId, episode.seasonId};
  Children episodes{browse, cancel, {Source::Episodes, list->season, {}}};
  auto current = episodes.find(episode.id, episode.episode);
  if (auto* error = std::get_if<MovieTvError>(&current)) return *error;
  if (auto error = episodes.arrange(order)) return *error;
  const int64_t target = int64_t(episodes.order.rank(std::get<int>(current))) + steps;
  MovieTvItem item;
  if (target >= 0 && target < episodes.first.total) {
    if (auto error = episodes.get(int(target), item)) return *error;
    return item;
  }

  if (order.seed && target < 0 && list->season == order.season) return std::nullopt;
  Children seasons{browse, cancel, {Source::Seasons, list->show, {}}};
  auto season = seasons.find(list->season, episode.season);
  if (auto* error = std::get_if<MovieTvError>(&season)) return *error;
  if (auto error = seasons.arrange(order)) return *error;
  const int direction = steps < 0 ? -1 : 1;
  int64_t skip = steps < 0 ? -target - 1 : target - episodes.first.total;
  const int here = seasons.order.rank(std::get<int>(season));
  for (int i = here + direction; i >= 0 && i < seasons.first.total; i += direction) {
    if (auto error = seasons.get(i, item, order.seed ? 0 : direction)) return *error;
    Children other{browse, cancel, {Source::Episodes, item.id, {}}};
    // Include the destination in the count request if it can fit. Next
    // at the end of a season normally needs just one row from the next.
    const int limit = skip >= kWindow ? 1 : (order.seed || steps < 0 ? kWindow : int(skip) + 1);
    if (auto error = other.read(other.first, 0, limit)) return *error;
    const int count = other.first.total;
    if (skip < count) {
      if (auto error = other.arrange(order)) return *error;
      const int index = steps < 0 ? count - 1 - int(skip) : int(skip);
      if (auto error = other.get(index, item)) return *error;
      list->season = other.query.id;
      return item;
    }
    skip -= count;
  }
  return std::nullopt;
}
