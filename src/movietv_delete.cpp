// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_access.h"

#include <algorithm>
#include <tuple>

namespace {
using Reason = MovieTvError::Reason;
using Cancel = MovieTvBrowse::Cancel;
using DeleteState = MovieTvView::Connected::Deletion;
using Plan = MovieTvDeletePlan;

// Clients verify library boundaries and shared files. The review must
// also have a named absolute file, with no hidden line or path changes.
bool path(const std::string& s) {
  if (s.empty() || s.size() > 4096 || s.find("://") != s.npos ||
      std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
  const bool drive = s.size() > 3 && s[1] == ':' &&
                     ((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'));
  const bool share = s.compare(0, 2, "\\\\") == 0;
  size_t at = drive ? 2 : share ? 1 : 0;
  if (s[at] != '/' && (!(drive || share) || s[at] != '\\')) return false;
  unsigned depth = 0;
  while (at != s.npos) {
    const auto start = at + 1;
    at = s.find_first_of("/\\", start);
    const auto part = s.substr(start, at - start);
    if (part.empty() || part == "." || part == "..") return false;
    ++depth;
  }
  return !share || depth > 2;
}

bool valid(Plan& p, const MovieTvDeleteTarget& target) {
  using Type = MovieTvItem::Type;
  if ((p.item.type != Type::Movie && p.item.type != Type::Episode) ||
      p.item.id != target.item || p.item.title.empty() || p.version != target.version ||
      p.revision.empty() || p.part.empty() || !p.bytes || !path(p.video)) return false;
  if (p.item.type == Type::Episode && (p.item.showTitle.empty() || p.item.season < 0 || p.item.episode <= 0))
    return false;
  if (p.scope == Plan::Scope::PossibleFolder) {
    if (p.item.type != Type::Movie || target.row != target.item || !path(p.folder) ||
        p.video.substr(0, p.video.find_last_of("/\\")) != p.folder) return false;
  } else if (!p.folder.empty()) return false;
  if (p.otherFiles.size() + p.sidecars.size() > 128) return false;
  for (auto* files : {&p.otherFiles, &p.sidecars}) {
    std::sort(files->begin(), files->end());
    if (std::adjacent_find(files->begin(), files->end()) != files->end()) return false;
    for (const auto& file : *files)
      if (!path(file) || file == p.video || file == p.folder) return false;
  }
  for (const auto& file : p.sidecars)
    if (std::binary_search(p.otherFiles.begin(), p.otherFiles.end(), file)) return false;
  return true;
}

// Jellyfin and Emby also delete files whose names only start with the
// episode's: Show S01E1 takes the subtitles of Show S01E10.
bool unpadded(const Plan& p) {
  const auto dot = p.video.rfind('.');
  return p.scope == Plan::Scope::MatchingSidecars && p.item.episode < 10 && dot != p.video.npos && dot > 1 &&
         p.video[dot - 1] == '0' + p.item.episode && (p.video[dot - 2] < '0' || p.video[dot - 2] > '9');
}

auto identity(const Plan& p) {
  const auto& i = p.item;
  return std::tie(i.type, i.id, i.section, i.title, i.year, i.showId, i.seasonId, i.showTitle, i.season,
                  i.episode, p.version, p.part, p.video, p.bytes, p.scope, p.folder, p.otherFiles, p.sidecars,
                  p.revision);
}
}  // namespace

MovieTvDeleteReview::MovieTvDeleteReview(MovieTvDeleteTarget id, Plan p, std::weak_ptr<MovieTvAccess> owner)
    : target(std::move(id)), plan(std::move(p)), owner_(std::move(owner)) {}

MovieTvResult<Plan> MovieTvAccess::prepareDelete(const MovieTvDeleteTarget& target, Cancel cancel) {
  if (target.server != server_.id || target.row.empty() || target.item.empty() || target.version.empty() ||
      !client_.service().abilities.deletion || !available() || failed_ || cancel)
    return MovieTvError{Reason::DeleteDenied};
  auto reply = client_.prepareDelete(server_, origin_, *home_, target, cancel);
  if (!available() || failed_ || cancel) return MovieTvError{Reason::DeleteChanged};
  if (auto* plan = std::get_if<Plan>(&reply)) {
    if (!valid(*plan, target)) return MovieTvError{Reason::DeleteChanged};
    if (unpadded(*plan)) return MovieTvError{Reason::DeleteDenied};
  }
  return reply;
}

bool MovieTvAccess::submit(const MovieTvReview& review, MovieTvView::Connected& view, bool busy) {
  if (review->owner_.lock().get() != this) return false;
  review->owner_.reset();  // consumed on the frame thread, even on a busy connection
  if (busy || !available() || failed_ || updating()) return false;
  view.deletion = std::make_shared<DeleteState>(DeleteState{review->target, DeleteState::Stage::Pending});
  queue({review->target.item, review});
  return true;
}

MovieTvAccess::Deleted MovieTvAccess::erase(const MovieTvDeleteReview& review, Cancel cancel) {
  const auto& target = review.target;
  const auto title = account_->title(target.item);
  std::unique_lock decision(decisions_, std::try_to_lock);
  std::unique_lock write(title->writes, std::try_to_lock);
  if (!decision || !write || title->watching) return {MovieTvError{Reason::DeleteDenied}};
  auto reply = prepareDelete(target, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return {*error};
  if (identity(review.plan) != identity(std::get<Plan>(reply)) || title->watching ||
      !available() || failed_ || cancel) return {MovieTvError{Reason::DeleteChanged}};
  auto error = client_.deleteItem(server_, origin_, target, cancel);
  if (error && error->reason != Reason::DeleteDenied && error->reason != Reason::DeleteChanged &&
      error->reason != Reason::Refused) return {MovieTvError{Reason::DeleteUnknown}};
  return {error};
}

// Publish the outcome first. A failed Home read cannot turn a completed
// deletion into an action the user might try again.
void MovieTvAccess::reload(MovieTvView::Connected& view, const Deleted& result) {
  view.update.reset();
  view.home = std::make_shared<const MovieTvHome>(MovieTvHome{view.home->libraries});
  view.deletion = std::make_shared<DeleteState>(
      DeleteState{view.deletion->target, DeleteState::Stage::Reloading, result.error});
  refreshing_ = std::make_unique<MovieTvJob<Reply>>([self = shared_from_this()](Cancel cancel) -> Reply {
    if (!self->available() || self->failed_ || cancel) return MovieTvError{Reason::Unreachable};
    auto reply = self->checked(self->client_.home(self->server_, self->origin_, cancel), cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
    return std::get<MovieTvHome>(std::move(reply));
  });
}
