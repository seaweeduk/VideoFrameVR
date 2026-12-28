// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_access.h"
#include "movietv_neighbor.h"
#include "stream_policy.h"

#include <algorithm>
#include <tuple>

using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;

MovieTvAccess::MovieTvAccess(MovieTvClient::Ready ready, const Decodes& decodes, StreamCleanup cleanup,
                             std::shared_ptr<MovieTvAccount> account)
    : server_(std::move(ready.server)), retryDownloadCheck_(server_.shared && ready.retryDownloadCheck),
      account_(std::move(account)), streamGeneration_(account_->streamGeneration),
      origin_(std::move(ready.origin)),
      home_(std::make_shared<const MovieTvHome>(std::move(ready.home))),
      client_(*movieTvClient(server_.service)), decodes_(decodes), cleanup_(std::move(cleanup)),
      preferences_(std::make_shared<const StreamPreferences>(server_.preferences)) {
  plexAccount_ = std::exchange(server_.credentials.plexAccount, {});
  if (origin_.route != MovieTvRoute::Relay && client_.service().abilities.downloads)
    downloadSections_ = std::move(ready.downloadSections);
}

void MovieTvAccess::failed(const MovieTvError& error, Cancel cancel) {
  if (cancel || disconnected_) return;
  if (error.reason == Reason::Refused) refused = true;
  // A download can discover a different server or certificate while
  // rechecking its grant. Retire that origin without probing it again.
  if (error.reason != Reason::Unreachable && error.reason != Reason::Certificate &&
      error.reason != Reason::WrongServer && error.reason != Reason::TooOld) return;
  std::lock_guard lock(mutex_);
  if (failed_ && failure_.reason != Reason::Unreachable) return;
  failure_ = error;
  failed_ = true;
}

std::optional<MovieTvError> MovieTvAccess::connectionError() {
  if (!failed_) return {};
  std::lock_guard lock(mutex_);
  return failure_;
}

void MovieTvAccess::checkDownloads(MovieTvTitle& title) const {
  const auto& abilities = client_.service().abilities;
  for (auto& version : title.versions)
    version.canPlayOffline = std::holds_alternative<StreamPlan>(planDownload(version, decodes_, abilities));
}

bool MovieTvAccess::allows(const std::string& section) const {
  std::lock_guard lock(downloadsMutex_);
  return available() && !section.empty() &&
         std::find(downloadSections_.begin(), downloadSections_.end(), section) != downloadSections_.end();
}

void MovieTvAccess::denyDownload(const std::string& section) {
  if (!server_.shared || disconnected_) return;
  std::lock_guard lock(downloadsMutex_);
  auto& ids = downloadSections_;
  if (viewerRefused_) ids.clear();
  else ids.erase(std::remove(ids.begin(), ids.end(), section), ids.end());
  downloadsChanged_ = true;
}

bool MovieTvAccess::refreshDownloads(MovieTvView::Connected& view) {
  if (!downloadsChanged_.exchange(false)) return false;
  std::lock_guard lock(downloadsMutex_);
  view.downloadSections = downloadSections_;
  return true;
}

MovieTvResult<MovieTvFile> MovieTvAccess::download(const MovieTvTitle& title, const std::string& version,
                                                    Cancel cancel) {
  if (!server_.shared) return client_.download(server_, origin_, title, version, decodes_, cancel);
  auto request = server_;
  request.credentials.plexAccount = plexAccount_.lock();
  auto result = client_.download(request, origin_, title, version, decodes_, cancel);
  if (auto* error = std::get_if<MovieTvError>(&result); error && !cancel && !disconnected_) {
    if (error->reason == Reason::WrongAccount) {
      viewerRefused_ = true;
      error->reason = Reason::PlaybackDenied;
    }
    if (error->reason == Reason::PlaybackDenied) denyDownload(title.item.section);
  }
  return result;
}

MovieTvResult<MovieTvOriginal> MovieTvAccess::original(const MovieTvPlay& play, Cancel cancel) {
  if (play.server != server_.id || play.item.empty() || play.version.empty())
    return MovieTvError{Reason::InvalidAddress};
  if (origin_.route == MovieTvRoute::Relay || !available() || cancel) return MovieTvError{Reason::Unreachable};
  if (!retryDownloadCheck_) {
    std::lock_guard lock(downloadsMutex_);
    if (downloadSections_.empty()) return MovieTvError{Reason::PlaybackDenied};
  }
  if (viewerRefused_) return MovieTvError{Reason::PlaybackDenied};
  auto reply = read(play.item, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  auto& title = std::get<MovieTvTitle>(reply);
  const auto* version = title.version(play.version);
  const auto* selected = version ? title.playItem(*version) : nullptr;
  if (!selected || selected->id != play.item || version->parts.size() != 1)
    return MovieTvError{Reason::NoVersions};
  if (!selected->playbackAllowed || (!retryDownloadCheck_ && !allows(selected->section)))
    return MovieTvError{Reason::PlaybackDenied};
  auto result = checked(download(title, play.version, cancel), cancel);
  if (auto* error = std::get_if<MovieTvError>(&result)) return *error;
  if (!available() || cancel) return MovieTvError{Reason::Unreachable};
  if (viewerRefused_ || (!retryDownloadCheck_ && !allows(selected->section)))
    return MovieTvError{Reason::PlaybackDenied};
  auto& file = std::get<MovieTvFile>(result);
  if (file.serverId != server_.id || file.item != play.item || file.version != play.version ||
      file.fileName != version->parts.front().name)
    return MovieTvError{Reason::InvalidReply};
  auto timeline = checked(client_.timeline(server_, origin_, title, *version, cancel), cancel);
  if (auto* error = std::get_if<MovieTvError>(&timeline)) return *error;
  title.timeline = std::get<TitleTimeline>(std::move(timeline));
  auto current = bookmark(selected->id, cancel, selected);
  if (auto* error = std::get_if<MovieTvError>(&current)) return *error;
  applyBookmark(title, std::get<MovieTvBookmark>(current));
  auto siblings = siblingBaselines(title, selected->id, cancel);
  if (auto* error = std::get_if<MovieTvError>(&siblings)) return *error;
  file.onRefused = [weak = weak_from_this()] {
    if (auto a = weak.lock()) a->refused = true;
  };
  return MovieTvOriginal{std::move(title), std::move(file), std::get<MovieTvSiblings>(std::move(siblings))};
}

void MovieTvAccess::preferences(std::shared_ptr<const StreamPreferences> next) {
  std::atomic_store(&preferences_, std::move(next));
}

MovieTvView::Connected MovieTvAccess::view() {
  MovieTvView::Connected result;
  result.home = home_;
  result.route = origin_.route;
  result.noSegmentProviders = origin_.noSegmentProviders;
  {
    std::lock_guard lock(downloadsMutex_);
    result.downloadSections = downloadSections_;
  }
  const auto weak = weak_from_this();
  result.picture.worker = [weak, client = &client_] {
    return [weak, get = client->pictureWorker()](const auto& ref, int width, int height, Cancel cancel) {
      auto a = weak.lock();
      if (!a || !a->available() || cancel) return std::string();
      auto reply = get ? get(a->server_, a->origin_, ref, width, height, cancel)
                       : a->client_.picture(a->server_, a->origin_, ref, width, height, cancel);
      if (!a->available() || cancel) return std::string();
      if (auto* bytes = std::get_if<std::string>(&reply)) return std::move(*bytes);
      if (std::get<MovieTvError>(reply).reason == Reason::Refused) a->refused = true;
      return std::string();
    };
  };
  // Every browse request belongs to this connection. The last argument
  // is the page worker's cancellation flag.
  auto bind = [weak](auto method) {
    return [weak, method](const auto&... args) {
      auto a = weak.lock();
      using Reply = decltype((a->client_.*method)(a->server_, a->origin_, *a->home_, args...));
      const auto& cancel = std::get<sizeof...(args) - 1>(std::tie(args...));
      if (!a || !a->available() || cancel) return Reply{MovieTvError{Reason::Unreachable}};
      auto reply = (a->client_.*method)(a->server_, a->origin_, *a->home_, args...);
      if (a->disconnected_ || cancel) return Reply{MovieTvError{Reason::Unreachable}};
      return a->checked(std::move(reply), cancel);
    };
  };
  result.browse.page = bind(&MovieTvClient::page);
  result.browse.title = [weak, fetch = bind(&MovieTvClient::title)](const std::string& id, Cancel cancel) {
    auto reply = fetch(id, cancel);
    auto* title = std::get_if<MovieTvTitle>(&reply);
    auto a = weak.lock();
    if (!title || !a || cancel) return reply;
    a->checkDownloads(*title);
    return reply;
  };
  if (client_.service().abilities.letterIndex) result.browse.letters = bind(&MovieTvClient::letters);
  result.browse.choices = bind(&MovieTvClient::choices);
  result.browse.search = bind(&MovieTvClient::search);
  if (client_.service().abilities.deletion)
    result.browse.prepareDelete = [weak](const MovieTvDeleteTarget& target, Cancel cancel)
        -> MovieTvResult<MovieTvReview> {
      auto a = weak.lock();
      if (!a) return MovieTvError{Reason::DeleteChanged};
      auto reply = a->checked(a->prepareDelete(target, cancel), cancel);
      if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
      return MovieTvReview(new MovieTvDeleteReview(target, std::get<MovieTvDeletePlan>(std::move(reply)), weak));
    };
  return result;
}

void MovieTvAccess::reconnect() {
  account_->connect(weak_from_this());
  std::lock_guard lock(mutex_);
  const auto before = pending_.size();
  for (const auto& play : account_->movies.pending(server_.id))
    if (!account_->title(play.item)->watching) pending_.push_back({play.item, play});
  if (pending_.size() != before) {
    pending_.push_back({{}, ReconnectHome{}});
    queued_ = true;
  }
}

void MovieTvAccess::disconnect() {
  disconnected_ = true;
  account_->connect({});
  refreshing_.reset();
}

void MovieTvAccess::change(MovieTvChange change) {
  queue({change.item, std::move(change)});
}

// The reporting thread posts after its Stop has reached the server. Manual
// changes also run one at a time so a slow write cannot undo a later one.
void MovieTvAccess::queue(Refresh refresh) {
  std::lock_guard lock(mutex_);
  pending_.push_back(std::move(refresh));
  queued_ = true;
}

// A missing original or a failed last write must not hide earlier changes.
MovieTvAccess::Fresh MovieTvAccess::reconnectHome(Cancel cancel) {
  Fresh fresh;
  for (const auto& id : reconnectShows_) {
    auto reply = read(id, cancel);
    if (auto* error = std::get_if<MovieTvError>(&reply)) {
      fresh.error = *error;
      if (!available() || failed_ || cancel) return fresh;
      continue;
    }
    auto& show = std::get<MovieTvTitle>(reply);
    auto& update = fresh.updates.emplace_back();
    update.item = std::move(show.item);
    update.nextEpisode = std::move(show.nextEpisode);
  }
  reconnectShows_.clear();
  auto home = checked(client_.home(server_, origin_, cancel), cancel);
  if (auto* error = std::get_if<MovieTvError>(&home)) fresh.error = *error;
  else fresh.home = std::make_shared<const MovieTvHome>(std::get<MovieTvHome>(std::move(home)));
  return fresh;
}

MovieTvAccess::Reply MovieTvAccess::refresh(const Refresh& task, Cancel cancel) {
  if (const auto* review = std::get_if<MovieTvReview>(&task.action)) return erase(**review, cancel);
  if (refused || disconnected_ || cancel) return MovieTvError{Reason::Unreachable};
  if (std::holds_alternative<ReconnectHome>(task.action)) return reconnectHome(cancel);
  const auto* change = std::get_if<MovieTvChange>(&task.action);
  const auto* retry = std::get_if<MovieTvPlay>(&task.action);
  auto reply = change ? edit(*change, cancel) : retry ? detail(*retry, cancel) : read(task.item, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) {
    // An Offline copy can outlive its original. Keep its local bookmark
    // without warning on every reconnect. Streamed edits have no version.
    if (retry && error->reason == Reason::NoVersions) {
      const auto saved = account_->movies.progress(*retry);
      if (saved && saved->pending && !saved->pending->version.empty()) return MissingOriginal{};
    }
    return *error;
  }
  Fresh fresh;
  auto& title = std::get<MovieTvTitle>(reply);
  if (!title.validPlayItems()) return MovieTvError{Reason::InvalidReply};
  // A post-Stop detail may predate the report. Keep split titles' combined
  // resume position rather than replacing it with the first file's offset.
  if (!change && !retry) {
    const auto* version = title.version({});
    if (version && version->parts.size() == 1) {
      auto current = bookmark(task.item, cancel, &title.item);
      if (auto* error = std::get_if<MovieTvError>(&current)) return *error;
      applyBookmark(title, std::get<MovieTvBookmark>(current));
    }
  }
  auto& u = fresh.updates.emplace_back();
  u.item = std::move(title.item);
  u.playItems = std::move(title.playItems);
  u.seriesWatchChanged = u.item.type == MovieTvItem::Type::Show && change &&
                         std::holds_alternative<MovieTvChange::Watched>(change->value);
  u.nextEpisode = std::move(title.nextEpisode);
  if (retry) {
    if (!u.item.showId.empty()) reconnectShows_.insert(u.item.showId);
    return fresh;
  }
  if (!u.item.showId.empty()) {
    auto parent = client_.title(server_, origin_, *home_, u.item.showId, cancel);
    if (auto* error = std::get_if<MovieTvError>(&parent)) return *error;
    auto& show = std::get<MovieTvTitle>(parent);
    u.show = std::move(show.item);
    u.nextEpisode = std::move(show.nextEpisode);
  }
  auto home = client_.home(server_, origin_, cancel);
  if (auto* error = std::get_if<MovieTvError>(&home)) return *error;
  fresh.home = std::make_shared<const MovieTvHome>(std::get<MovieTvHome>(std::move(home)));
  return fresh;
}

bool MovieTvAccess::update(MovieTvView::Connected& view, std::optional<MovieTvError>& error) {
  if (!refreshing_) {
    Refresh task;
    {
      std::lock_guard lock(mutex_);
      if (pending_.empty()) return false;
      task = std::move(pending_.front());
      pending_.pop_front();
      queued_ = !pending_.empty();
    }
    refreshing_ = std::make_unique<MovieTvJob<Reply>>(
        [self = shared_from_this(), task = std::move(task)](const auto& cancel) {
          auto reply = self->refresh(task, cancel);
          if (auto* error = std::get_if<MovieTvError>(&reply)) self->failed(*error, cancel);
          return reply;
        });
  }
  Reply result;
  if (!refreshing_->take(result)) return false;
  refreshing_.reset();
  if (std::holds_alternative<MissingOriginal>(result)) return false;
  if (auto* deleted = std::get_if<Deleted>(&result)) {
    if (deleted->error) {
      error = *deleted->error;
      failed(*error, disconnected_);
    }
    reload(view, *deleted);
    return true;
  }
  using Deletion = MovieTvView::Connected::Deletion;
  if (view.deletion && view.deletion->stage == Deletion::Stage::Reloading) {
    auto* home = std::get_if<MovieTvHome>(&result);
    if (home) view.home = std::make_shared<const MovieTvHome>(std::move(*home));
    else error = std::get<MovieTvError>(result);
    view.deletion = std::make_shared<Deletion>(Deletion{view.deletion->target,
        home ? Deletion::Stage::Done : Deletion::Stage::ReloadFailed, view.deletion->error});
    return true;
  }
  if (auto* failure = std::get_if<MovieTvError>(&result)) {
    error = *failure;
    return false;
  }
  auto& fresh = std::get<Fresh>(result);
  if (fresh.error) error = *fresh.error;
  // The menu retains its last snapshot. While rendering is paused, keep
  // the rows it hasn't seen yet together with the final Home refresh.
  if (view.update.use_count() == 1) {
    for (auto& row : fresh.updates) view.update->push_back(std::move(row));
  } else {
    view.update = std::make_shared<std::vector<MovieTvUpdate>>(std::move(fresh.updates));
  }
  if (fresh.home) view.home = std::move(fresh.home);
  return true;
}

MovieTvPlayback::Neighbor MovieTvAccess::step(const MovieTvItem& item, std::optional<MovieTvEpisodeList> list,
                                              int steps, Cancel cancel, const MovieTvOrder& order) {
  if (disconnected_ || refused || cancel) return MovieTvError{Reason::Unreachable};
  auto next = movieTvNeighbor(view().browse, item, list, steps, cancel, order);
  if (auto* error = std::get_if<MovieTvError>(&next)) return *error;
  if (cancel) return MovieTvError{Reason::Unreachable};
  const auto& target = std::get<std::optional<MovieTvItem>>(next);
  if (!target) return std::optional<OpenRequest>{};
  if (target->type == MovieTvItem::Type::Unsupported) return MovieTvError{Reason::PlaybackDenied};
  auto opened = resolve({server_.id, target->id, {}, false, target->playlist, false, std::move(list)}, cancel);
  if (auto* error = std::get_if<MovieTvError>(&opened)) return *error;
  return std::get<OpenRequest>(std::move(opened));
}
