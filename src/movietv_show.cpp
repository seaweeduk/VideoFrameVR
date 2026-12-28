// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_show.h"

#include <algorithm>
#include <utility>

namespace {

using Type = MovieTvItem::Type;
using Source = MovieTvQuery::Source;

bool sameSeason(const MovieTvItem& season, const MovieTvItem& item) {
  if (item.type == Type::Season) return season.id == item.id;
  if (!item.seasonId.empty()) return season.id == item.seasonId;
  return season.season == item.season;
}

// No server recommendation: use the opening page, without fetching other
// seasons or changing the button as more pages arrive.
int suggested(const MovieTvList& episodes) {
  std::optional<int> first, after;
  for (int i = 0; const auto* item = episodes.at(i); ++i) {
    if (item->watched) {
      after.reset();
      continue;
    }
    if (item->position > 0) return i;
    if (!first) first = i;
    if (!after) after = i;
  }
  return after.value_or(first.value_or(0));
}

}  // namespace

MovieTvShow::MovieTvShow(MovieTvTitle detail, MovieTvBrowse browse, MovieTvItem initial)
    : title(std::move(detail)),
      seasons_(browse, {Source::Seasons, title.item.id, {}}),
      episodes_(std::move(browse), {Source::Episodes, {}, {}}),
      target_(std::move(initial)) {
  if (target_.type == Type::Show && title.nextEpisode) target_ = *title.nextEpisode;
  seasons_.want(0, 1, true);
}

bool MovieTvShow::update() {
  const bool opening = !episodes_.known();
  const bool seasonsChanged = seasons_.update();
  const bool episodesChanged = episodes_.update();
  if (!seasonsChanged && !episodesChanged) return false;
  if (selected_ && *selected_ >= seasons_.total()) {
    selected_.reset();
    stage_ = Stage::FindSeason;
    cursor_ = 0;
    episodes_.reset({Source::Episodes, {}, {}});
    expanded_.clear();
  }
  if (locating()) {
    locate();
  } else if (opening && episodes_.known() && !title.nextEpisode) {
    fallback_ = suggested(episodes_);
    if (target_.type == Type::Show && fallback_) focus(fallback_);
  }
  return true;
}

void MovieTvShow::cancel() {
  seasons_.cancel();
  episodes_.cancel();
}

void MovieTvShow::retry() {
  seasons_.retry();
  episodes_.retry();
}

void MovieTvShow::refresh(const MovieTvUpdate& update) {
  const auto& show = update.show ? *update.show : update.item;
  if (show.id != title.item.id) {
    // A grouped episode can have a different parent. Refresh only its
    // exact row, never this show's header or suggestion from that parent.
    if (update.item.type == Type::Episode) {
      episodes_.refresh(update.item);
      const auto* current = episodes_.at(fallback_);
      if (update.item.showId == title.item.id || (current && current->id == update.item.id))
        fallback_ = suggested(episodes_);
    }
    return;
  }
  const bool all = update.seriesWatchChanged || (!update.show && title.item.watched != show.watched);
  title.item = show;
  title.nextEpisode = update.nextEpisode;
  if (all && selected_) {
    // A single server action may have changed every episode.
    episodes_.reset(episodes_.query());
    expanded_.clear();
  } else if (update.show) {
    episodes_.refresh(update.item);
    fallback_ = suggested(episodes_);
  }
}

void MovieTvShow::wantSeasons(int capacity) {
  capacity = std::max(1, capacity);
  if (capacity != capacity_) {
    capacity_ = capacity;
    seasonStart_ = selected_.value_or(0) / capacity_ * capacity_;
  }
  if (stage_ == Stage::FindSeason) {
    seasons_.want(cursor_, 1, true);
    return;
  }
  if (seasonStart_ >= seasons_.total()) seasonStart_ = selected_.value_or(0) / capacity_ * capacity_;
  seasons_.want(seasonStart_, capacity_, true);
}

void MovieTvShow::turnSeasons(int direction) {
  if (direction < 0 && seasonStart_ > 0) seasonStart_ -= capacity_;
  if (direction > 0 && seasons_.total() - seasonStart_ > capacity_) seasonStart_ += capacity_;
}

void MovieTvShow::openSeason(int index) {
  selected_ = index;
  seasonStart_ = index / capacity_ * capacity_;
  episodes_.reset({Source::Episodes, seasons_.at(index)->id, {}});
  firstEpisode_ = 0;
  forward_ = true;
  expanded_.clear();
  fallback_ = 0;
  focus_.reset();
  probe_.reset();
}

void MovieTvShow::selectSeason(int index) {
  if (!seasons_.at(index) || index == selected_) return;
  openSeason(index);
  focus(0);
}

void MovieTvShow::focus(int index) {
  if (stage_ == Stage::FindEpisode) fallback_ = index;
  stage_ = Stage::Browsing;
  focus_ = index;
}

std::optional<int> MovieTvShow::takeFocus() {
  return std::exchange(focus_, std::nullopt);
}

// Search only the season list and the chosen season. Numbers can have
// gaps, duplicates and specials, so only the server's id confirms a hit.
void MovieTvShow::locate() {
  if (stage_ == Stage::FindEpisode) return locateEpisode();
  if (!seasons_.known()) return;
  if (!seasons_.total()) {
    title.nextEpisode.reset();
    return focus(0);
  }
  while (cursor_ < seasons_.total()) {
    const auto* season = seasons_.at(cursor_);
    if (!season) return seasons_.want(cursor_, 1, true);
    if (target_.type == Type::Show ? season->season != 0 : sameSeason(*season, target_)) break;
    ++cursor_;
  }
  const bool found = cursor_ < seasons_.total();
  if (!found && title.nextEpisode && target_.id == title.nextEpisode->id) title.nextEpisode.reset();
  openSeason(found ? cursor_ : 0);
  if (!found || target_.type != Type::Episode) return focus(0);
  stage_ = Stage::FindEpisode;
  cursor_ = 0;
  if (target_.episode > 0) probe_ = target_.episode - 1;
  locateEpisode();
}

void MovieTvShow::locateEpisode() {
  if (!episodes_.known()) return episodes_.want(0, 1, true);
  while (cursor_ < episodes_.total()) {
    const auto* item = episodes_.at(cursor_);
    if (!item) break;
    if (item->id == target_.id) return focus(cursor_);
    ++cursor_;
  }
  // A number only suggests a page. Look on both sides of the guess in
  // case there was a gap or a double episode, then resume at the first hole.
  if (probe_ && *probe_ >= cursor_ && *probe_ < episodes_.total()) {
    if (!episodes_.at(*probe_)) return episodes_.want(*probe_, 1, true);
    for (int i = *probe_; i > cursor_ && episodes_.at(i); --i)
      if (episodes_.at(i)->id == target_.id) return focus(i);
    for (int i = *probe_ + 1; const auto* item = episodes_.at(i); ++i)
      if (item->id == target_.id) return focus(i);
  }
  probe_.reset();
  if (cursor_ < episodes_.total()) return episodes_.want(cursor_, 1, true);
  if (title.nextEpisode && target_.id == title.nextEpisode->id) title.nextEpisode.reset();
  focus(0);
}

void MovieTvShow::wantEpisodes(int first, int count) {
  if (!selected_) return;
  if (stage_ == Stage::FindEpisode) {
    if (probe_ && *probe_ < episodes_.total()) return episodes_.want(*probe_, 1, true);
    return episodes_.want(cursor_, 1, true);
  }
  if (first != firstEpisode_) forward_ = first > firstEpisode_;
  firstEpisode_ = first;
  episodes_.want(first, count, forward_);
}

const MovieTvItem* MovieTvShow::next() const {
  if (title.nextEpisode) return &*title.nextEpisode;
  return episodes_.at(fallback_);
}

void MovieTvShow::toggleEpisode(int index) {
  if (!episodes_.at(index)) return;
  if (!expanded_.erase(index)) expanded_.insert(index);
}
