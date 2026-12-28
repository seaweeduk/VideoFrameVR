// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_list.h"

#include <algorithm>
#include <climits>
#include <iterator>
#include <utility>

namespace {

constexpr int kPageSize = 32;

int pageStart(int index) { return index - index % kPageSize; }

}  // namespace

MovieTvList::MovieTvList(MovieTvBrowse browse, MovieTvQuery query)
    : browse_(std::move(browse)), query_(std::move(query)) {}

MovieTvList::MovieTvList(const std::vector<MovieTvItem>& credits)
    : query_{MovieTvQuery::Source::Credits}, total_(int(credits.size())) {
  for (int i = 0; i < total(); ++i) pages_[pageStart(i)].push_back(credits[i]);
}

const MovieTvItem* MovieTvList::at(int index) const {
  if (index < 0 || index >= total()) return nullptr;
  auto page = pages_.find(pageStart(index));
  if (page == pages_.end()) return nullptr;
  const auto& items = page->second;
  const int i = index - page->first;
  return i < int(items.size()) ? &items[i] : nullptr;
}

void MovieTvList::reset(MovieTvQuery query) {
  state_ = Idle{};
  const bool same = query.id == query_.id && query.source == query_.source;
  if (!same) {
    filters_.clear();
    sorts_.clear();
    unfiltered_.reset();
  }
  if (!same || query.filters != query_.filters) {
    index_ = Needed{};
    letters_.clear();
    total_.reset();
  }
  query_ = std::move(query);
  pages_.clear();
}

void MovieTvList::cancel() {
  state_ = Idle{};
  if (std::holds_alternative<std::unique_ptr<IndexJob>>(index_)) index_ = Needed{};
}

void MovieTvList::requestLetters() {
  if (query_.source != MovieTvQuery::Source::Library || !browse_.letters ||
      !std::holds_alternative<Needed>(index_) || !indexWorker_.expired()) return;
  auto query = std::make_shared<const MovieTvQuery>(query_);
  indexWorker_ = query;
  index_ = std::make_unique<IndexJob>([fetch = browse_.letters, query](const auto& cancel) {
    return fetch(*query, cancel);
  });
}

bool MovieTvList::takeLetters() {
  auto* job = std::get_if<std::unique_ptr<IndexJob>>(&index_);
  MovieTvResult<std::vector<MovieTvLetter>> result;
  if (!job || !(*job)->take(result)) return false;
  index_ = Done{};
  auto* rows = std::get_if<std::vector<MovieTvLetter>>(&result);
  if (!rows || rows->empty()) return false;
  int sum = 0;
  for (const auto& row : *rows) {
    if (row.count < 0 || row.count > INT_MAX - sum) return false;
    sum += row.count;
  }
  if (!sum || (known() && sum != total())) return false;
  letters_ = std::move(*rows);
  total_ = sum;
  if (query_.filters.empty()) unfiltered_ = sum;
  return true;
}

// Keep the order, even if a random grid contains the same title twice.
void MovieTvList::refresh(const MovieTvItem& item) {
  using Type = MovieTvItem::Type;
  bool membershipChanged = false;
  for (auto it = pages_.begin(); it != pages_.end();) {
    // A series update doesn't say which episodes changed. Refetch just
    // the affected windows of mixed lists when they come back into view.
    bool reload = false;
    for (auto& row : it->second) {
      if (item.type == Type::Show && row.type == Type::Episode && row.showId == item.id)
        reload = true;
      if (row.type == item.type && row.id == item.id) {
        if ((query_.filters.count("favorites") && !item.favorite) ||
            (query_.filters.count("watch") &&
             (row.type == Type::Show || row.watched != item.watched || row.position != item.position)))
          membershipChanged = true;
        row.watched = item.watched;
        row.favorite = item.favorite;
        row.position = item.position;
        row.playCount = item.playCount;
        row.userRating = item.userRating;
      }
    }
    if (reload) {
      cancel();
      it = pages_.erase(it);
    } else {
      ++it;
    }
  }
  // A removed match shifts every later server offset. Reload this grid
  // alone and fetch its new total even if the last match disappeared.
  if (membershipChanged) {
    reset(query_);
    total_.reset();
    letters_.clear();
    index_ = Needed{};
  }
}

const MovieTvError* MovieTvList::error() const {
  auto* failed = std::get_if<Failed>(&state_);
  return failed ? &failed->error : nullptr;
}

void MovieTvList::retry() {
  if (auto* failed = std::get_if<Failed>(&state_)) start(failed->offset);
}

void MovieTvList::want(int first, int count, bool forward) {
  requestLetters();
  first_ = std::clamp(first, 0, INT_MAX - 1);
  count_ = std::max(count, 0);
  forward_ = forward;
  schedule();
}

// A short reply fills a prefix. Continue at its end rather than fetching
// those items again or leaving holes on servers with a smaller page cap.
std::optional<int> MovieTvList::missing(int first, int end) const {
  for (int64_t base = pageStart(first); base < end; base += kPageSize) {
    auto page = pages_.find(int(base));
    if (page == pages_.end()) return int(base);
    const int next = int(base) + int(page->second.size());
    if (next < end && next < base + kPageSize) return next;
  }
  return {};
}

void MovieTvList::schedule() {
  std::optional<int> offset;
  if (!known()) {
    offset = pageStart(first_);  // get a count even before the first layout
  } else if (count_ && first_ < total()) {
    const int end = first_ + std::min(count_, total() - first_);
    offset = missing(first_, end);
    if (!offset) {
      offset = forward_ ? missing(end, end + std::min(count_, total() - end))
                        : missing(std::max(0, first_ - count_), first_);
    }
    // A letter jump can overtake the first page, which carries the controls.
    // Fill the destination first, then recover that page if still needed.
    if (!offset && query_.source == MovieTvQuery::Source::Library &&
        sorts_.empty() && filters_.empty() && !pages_.count(0)) offset = 0;
  }
  if (!offset) {
    state_ = Idle{};
    return;
  }
  if (auto* loading = std::get_if<Loading>(&state_); loading && loading->offset == *offset) return;
  if (auto* failed = std::get_if<Failed>(&state_); failed && failed->offset == *offset) return;
  start(*offset);
}

void MovieTvList::start(int offset) {
  // Replacing the mailbox invalidates even a late reply for the same offset.
  // Let one new call overtake a cancelled worker. If both are still inside
  // page(), keep just the latest target until a worker releases its query.
  state_ = Pending{offset};
  for (auto& slot : workers_) {
    if (!slot.expired()) continue;
    auto query = std::make_shared<const MovieTvQuery>(query_);
    slot = query;
    const int limit = std::min(kPageSize - offset % kPageSize, total_.value_or(INT_MAX) - offset);
    auto job = std::make_unique<Job>(
        [page = browse_.page, query, offset, limit](const auto& cancel) -> MovieTvResult<MovieTvPage> {
          if (!page) return MovieTvError{MovieTvError::Reason::InvalidReply, {}};
          return page(*query, offset, limit, cancel);
        });
    state_ = Loading{offset, limit, std::move(job)};
    return;
  }
}

void MovieTvList::store(MovieTvPage page) {
  if (page.total < total()) {
    pages_.erase(pages_.lower_bound(page.total), pages_.end());
    if (!pages_.empty()) {
      auto& [base, items] = *pages_.rbegin();
      if (int(items.size()) > page.total - base) items.resize(page.total - base);
    }
  }
  if (page.total != total()) letters_.clear();
  total_ = page.total;
  if (query_.filters.empty()) unfiltered_ = page.total;
  if (!page.sorts.empty()) sorts_ = std::move(page.sorts);
  if (!page.filters.empty()) filters_ = std::move(page.filters);
  if (page.items.empty()) return;
  auto& items = pages_[pageStart(page.offset)];
  if (items.empty()) items = std::move(page.items);
  else items.insert(items.end(), std::make_move_iterator(page.items.begin()),
                    std::make_move_iterator(page.items.end()));
}

bool MovieTvList::update() {
  if (count_) requestLetters();
  const bool indexed = takeLetters();
  if (auto* pending = std::get_if<Pending>(&state_)) {
    start(pending->offset);
    return indexed;
  }
  auto* loading = std::get_if<Loading>(&state_);
  MovieTvResult<MovieTvPage> reply;
  if (!loading || !loading->job->take(reply)) return indexed;
  const int offset = loading->offset;
  // The first page tells us which orders the library still offers.
  // Some servers reject a retired field instead of returning that page.
  if (!offset && query_.source == MovieTvQuery::Source::Library && sorts_.empty() && !query_.sort.empty()) {
    const auto* page = std::get_if<MovieTvPage>(&reply);
    if (!page || std::none_of(page->sorts.begin(), page->sorts.end(),
                              [&](const auto& field) { return field.id == query_.sort; })) {
      query_.sort.clear();
      query_.descending = false;
      reset(query_);
      schedule();
      return true;
    }
  }
  if (auto* failure = std::get_if<MovieTvError>(&reply)) {
    state_ = Failed{offset, std::move(*failure)};
    return true;
  }
  auto& page = std::get<MovieTvPage>(reply);
  if (page.offset != offset || page.total < 0 ||
      page.items.size() > size_t(std::min(loading->limit, std::max(0, page.total - offset))) ||
      (page.items.empty() && offset < page.total)) {
    state_ = Failed{offset, {MovieTvError::Reason::InvalidReply, {}}};
    return true;
  }
  store(std::move(page));
  state_ = Idle{};
  schedule();
  return true;
}
