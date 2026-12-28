// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_filters.h"

#include "movietv_list.h"
#include "stash_text.h"
#include "strings.h"

#include <algorithm>
#include <utility>

using Mode = MovieTvFilter::Mode;

const MovieTvFilter* MovieTvFilters::current(const MovieTvList& list) const {
  const MovieTvFilter* first = nullptr;
  for (const auto& filter : list.filters()) {
    if (filter.mode == Mode::Toggle) continue;
    if (filter.id == current_) return &filter;
    if (!first) first = &filter;
  }
  return first;
}

const MovieTvFilters::Choices& MovieTvFilters::choices(const MovieTvFilter& filter) const {
  if (!filter.choices.empty()) return filter.choices;
  const auto it = fetched_.find(filter.id);
  return it == fetched_.end() ? filter.choices : it->second;
}

void MovieTvFilters::search(const MovieTvFilter& filter, const std::string& text, const MovieTvStrings& labels) {
  if (filter.id != current_ || text == search_) return;
  search_ = text;
  choiceRow = 0;
  matches_.clear();
  if (search_.empty()) return;
  const auto words = searchFold(text);
  for (const auto& option : choices(filter))
    if (searchFold(option.label ? labels.*option.label : option.title).find(words) != std::string::npos)
      matches_.push_back(option);
}

void MovieTvFilters::open(const MovieTvList& list) {
  const auto* filter = current(list);
  if (!filter) return close();
  if (filter->id != current_ || std::holds_alternative<Closed>(state_)) show(list, *filter);
}

void MovieTvFilters::close() {
  if (!search_.empty()) choiceRow = 0;
  search_.clear();
  matches_.clear();
  state_ = Closed{};  // dropping the job cancels the request, even on a quick reopen
}

void MovieTvFilters::show(const MovieTvList& list, const MovieTvFilter& filter) {
  if (current_ != filter.id) {
    close();
    choiceRow = 0;
  }
  current_ = filter.id;
  state_ = Ready{};
  if (!filter.choices.empty() || fetched_.count(current_)) return;
  // Get every alternative, not just those matching the current selection.
  auto query = list.query();
  query.filters.clear();
  state_ = std::make_unique<Job>(
      [load = list.browse().choices, query = std::move(query), id = current_](const auto& cancel)
          -> MovieTvResult<Choices> {
        if (!load) return MovieTvError{MovieTvError::Reason::InvalidReply, {}};
        return load(query, id, cancel);
      });
}

bool MovieTvFilters::update() {
  auto* job = std::get_if<std::unique_ptr<Job>>(&state_);
  MovieTvResult<Choices> reply;
  if (!job || !(*job)->take(reply)) return false;
  if (auto* error = std::get_if<MovieTvError>(&reply)) {
    state_ = std::move(*error);
  } else {
    fetched_.emplace(current_, std::move(std::get<Choices>(reply)));
    state_ = Ready{};
  }
  return true;
}

bool MovieTvFilters::press(MovieTvList& list, const std::string& id, std::optional<std::string> value) {
  const auto& filters = list.filters();
  const auto it = std::find_if(filters.begin(), filters.end(), [&](const auto& f) { return f.id == id; });
  if (it == filters.end()) return false;
  if (it->mode == Mode::Toggle) {
    value = "1";
  } else if (!value) {
    choiceRow = 0;
    if (id != current_ || !loading()) show(list, *it);
    return false;
  }

  auto query = list.query();
  auto& selected = query.filters[id];
  const auto chosen = std::find(selected.begin(), selected.end(), *value);
  if (chosen != selected.end()) {
    selected.erase(chosen);
    if (selected.empty()) query.filters.erase(id);
  } else {
    if (it->mode != Mode::Many) selected.clear();
    selected.push_back(std::move(*value));
  }
  list.reset(std::move(query));
  return true;
}

void MovieTvFilters::clear(MovieTvList& list) {
  auto query = list.query();
  query.filters.clear();
  list.reset(std::move(query));
}
