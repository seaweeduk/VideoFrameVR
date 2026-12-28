// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_access.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {
using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;
using Event = PlaybackReporter::Event;
using Report = PlaybackReporter::Report;
using Completion = MovieTvAbilities::Completion;
using Bookmarks = std::map<std::string, MovieTvBookmark>;

bool same(const MovieTvBookmark& a, const MovieTvBookmark& b) {
  return a.positionMs == b.positionMs && a.watched == b.watched && a.playCount == b.playCount;
}

// A deleted file can leave a title or another cut behind. A bookmark
// alone cannot establish that a copy still has a remote destination.
bool hasOriginal(const MovieTvTitle& title, const MovieTvPlay& play, const MovieTvCopy* copy) {
  if (play.version.empty() || title.item.id != play.item) return false;
  const auto* v = title.version(play.version);
  const auto* item = v ? title.playItem(*v) : nullptr;
  if (!item || item->id != play.item || !item->playbackAllowed || v->parts.size() != 1 ||
      std::count_if(title.versions.begin(), title.versions.end(),
                    [&](const auto& other) { return other.id == play.version; }) != 1) return false;
  const auto& part = v->parts.front();
  if (part.id.empty() || part.name.empty() || !part.bytes ||
      (!part.sourceId.empty() && part.sourceId != play.version)) return false;
  if (!copy) return true;  // a pending edit can outlive a removed download
  if (copy->version.parts.size() != 1) return false;
  const auto& saved = copy->version.parts.front();
  return part.id == saved.id && part.name == saved.name && part.bytes == saved.bytes;
}

bool applied(Completion rule, const MovieTvBookmark& before, const MovieTvEdit& edit, const MovieTvBookmark& now) {
  if (!edit.finished) return now.positionMs == edit.positionMs;
  if (!now.watched || now.positionMs) return false;
  if (rule == Completion::WatchedAtZero) return true;
  if (before.playCount && now.playCount) return *now.playCount > *before.playCount;
  return !before.watched;
}

void setBookmark(MovieTvItem& item, const MovieTvBookmark& b) {
  item.position = b.positionMs / 1000.;
  item.watched = b.watched;
  item.playCount = b.playCount;
  item.progressChangedMs = b.changedMs;
}

// A deferred completion can also clear other cuts. Never wait for another
// title while holding this one: a simultaneous reconciliation may own it.
struct SiblingGuard {
  std::vector<std::shared_ptr<MovieTvAccount::Title>> titles;
  std::vector<std::unique_lock<std::mutex>> locks;

  bool acquire(MovieTvAccount& account, const MovieTvTitle& title, const MovieTvSiblings& before) {
    if (!before || before->empty() || before->size() > MovieTvProgress::kMaxSiblings ||
        title.playItems.size() != before->size() + 1) return false;
    for (const auto& [version, item] : title.playItems) {
      if (item.id == title.item.id) continue;
      if (!before->count(item.id)) return false;
      titles.push_back(account.title(item.id));
      if (!locks.emplace_back(titles.back()->writes, std::try_to_lock).owns_lock()) return false;
    }
    return true;
  }

  bool busy(const Offline::Movies& movies, const std::string& server, const MovieTvSiblings& before) const {
    if (titles.empty()) return false;
    for (const auto& title : titles)
      if (title->watching) return true;
    for (const auto& [id, b] : *before)
      if (auto state = movies.progress({server, id}); state && state->pending) return true;
    return false;
  }
};

// Only clean copies may adopt a new group snapshot. Take their revisions
// before the reads so a watch or edit in the meantime always wins.
template <class Read>
void refreshGroup(MovieTvAccount& account, const MovieTvPlay& play, MovieTvTitle& title, Read read) {
  if (title.playItems.size() <= 1) return;
  std::map<std::string, MovieTvProgress> clean;
  for (const auto& [version, item] : title.playItems) {
    auto state = account.movies.progress({play.server, item.id});
    if (state && !state->pending && !account.title(item.id)->watching)
      clean.emplace(item.id, *state);
  }
  auto result = read();
  const auto* fresh = std::get_if<MovieTvSiblings>(&result);
  if (!fresh || !*fresh) return;
  for (auto& [version, item] : title.playItems) {
    if (item.id != play.item) {
      auto b = (*fresh)->find(item.id);
      if (b == (*fresh)->end()) return;
      setBookmark(item, b->second);
    }
    auto it = clean.find(item.id);
    if (it == clean.end() || account.title(item.id)->watching) continue;
    auto& next = it->second;
    if (item.id == play.item) {
      next.siblings = *fresh;
    } else {
      next.baseline = movieTvBookmark(item);
      auto others = std::make_shared<Bookmarks>(**fresh);
      others->erase(item.id);
      others->emplace(play.item, movieTvBookmark(title.item));
      next.siblings = std::move(others);
    }
    account.movies.replace({play.server, item.id}, next);
  }
}

// A frame can stage a later position while the server is replying. That
// position now follows our confirmed write, not a competing server edit.
void confirm(const Offline::Movies& movies, const MovieTvPlay& play, const MovieTvProgress& sent,
             const MovieTvBookmark& observed, bool clear) {
  while (auto latest = movies.progress(play)) {
    if (!same(latest->baseline, sent.baseline)) return;
    if (latest->revision == sent.revision) {
      if (clear) latest->pending.reset();
    } else if (!latest->pending) {
      return;
    }
    latest->baseline = observed;
    if (movies.replace(play, *latest)) return;
  }
}

}  // namespace

std::shared_ptr<MovieTvAccount::Title> MovieTvAccount::title(const std::string& item) {
  std::lock_guard lock(mutex_);
  for (auto it = titles_.begin(); it != titles_.end();) {
    if (it->second.expired()) it = titles_.erase(it);
    else ++it;
  }
  auto& entry = titles_[item];
  if (auto title = entry.lock()) return title;
  auto title = std::make_shared<Title>();
  entry = title;
  return title;
}

void MovieTvAccount::connect(std::weak_ptr<MovieTvAccess> access) {
  std::lock_guard lock(mutex_);
  access_ = std::move(access);
}

std::shared_ptr<MovieTvAccess> MovieTvAccount::current() {
  std::lock_guard lock(mutex_);
  auto access = access_.lock();
  return access && access->available() ? access : nullptr;
}

MovieTvResult<MovieTvTitle> MovieTvAccess::read(const std::string& item, Cancel cancel) {
  if (cancel || !available() || streamGeneration_ != account_->streamGeneration) return MovieTvError{Reason::Unreachable};
  auto result = checked(client_.title(server_, origin_, *home_, item, cancel), cancel);
  if (refused) return MovieTvError{Reason::Refused};
  if (cancel || disconnected_ || streamGeneration_ != account_->streamGeneration) return MovieTvError{Reason::Unreachable};
  if (auto* title = std::get_if<MovieTvTitle>(&result); title && title->item.id != item)
    return MovieTvError{Reason::InvalidReply};
  return result;
}

void MovieTvAccess::applyBookmark(MovieTvTitle& title, const MovieTvBookmark& bookmark) {
  setBookmark(title.item, bookmark);
  for (auto& [version, item] : title.playItems)
    if (item.id == title.item.id) setBookmark(item, bookmark);
}

MovieTvResult<MovieTvBookmark> MovieTvAccess::bookmark(const std::string& item, Cancel cancel,
                                                       const MovieTvItem* detail, std::string_view copyVersion) {
  if (cancel || !available() || streamGeneration_ != account_->streamGeneration) return MovieTvError{Reason::Unreachable};
  if (item.empty() || (detail && detail->id != item)) return MovieTvError{Reason::InvalidReply};
  if (auto reader = client_.bookmarkReader()) {
    auto result = checked(reader(server_, origin_, item, copyVersion, cancel), cancel);
    if (refused) return MovieTvError{Reason::Refused};
    if (cancel || disconnected_ || streamGeneration_ != account_->streamGeneration)
      return MovieTvError{Reason::Unreachable};
    return result;
  }
  if (detail) return movieTvBookmark(*detail);
  auto reply = read(item, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  return movieTvBookmark(std::get<MovieTvTitle>(reply).item);
}

MovieTvResult<MovieTvSiblings> MovieTvAccess::siblingBaselines(const MovieTvTitle& title,
                                                              const std::string& selected, Cancel cancel) {
  if (cancel || !available() || streamGeneration_ != account_->streamGeneration) return MovieTvError{Reason::Unreachable};
  if (title.playItems.size() > MovieTvProgress::kMaxSiblings + 1 || !title.validPlayItems())
    return MovieTvError{Reason::InvalidReply};
  if (title.playItems.size() <= 1) {
    if (selected != title.item.id) return MovieTvError{Reason::InvalidReply};
    return MovieTvSiblings{};
  }
  if (std::none_of(title.playItems.begin(), title.playItems.end(), [&](const auto& e) { return e.second.id == selected; }))
    return MovieTvError{Reason::InvalidReply};
  // Per-cut watched writes cannot clear another cut's bookmark. There
  // is no sibling baseline to collect at download or refresh afterwards.
  if (client_.service().abilities.versionEdits) return MovieTvSiblings{};
  auto entries = std::make_shared<Bookmarks>();
  for (const auto& [version, item] : title.playItems) {
    if (item.id == selected) continue;
    auto result = bookmark(item.id, cancel, &item);
    if (auto* error = std::get_if<MovieTvError>(&result)) return *error;
    entries->emplace(item.id, std::get<MovieTvBookmark>(result));
  }
  if (entries->size() + 1 != title.playItems.size()) return MovieTvError{Reason::InvalidReply};
  return MovieTvSiblings{std::move(entries)};
}

// Called on reconnect and on open. Read immediately before any write,
// even when the previous attempt appeared to fail.
MovieTvResult<MovieTvTitle> MovieTvAccess::detail(const MovieTvPlay& play, Cancel cancel) {
  const auto& movies = account_->movies;
  if (!movies.progress(play)) return read(play.item, cancel);
  auto state = account_->title(play.item);
  std::lock_guard lock(state->writes);
  auto saved = movies.progress(play);
  auto reply = read(play.item, cancel);
  auto* title = std::get_if<MovieTvTitle>(&reply);
  if (!title || !saved || state->watching) return reply;
  if (!title->validPlayItems()) return MovieTvError{Reason::InvalidReply};
  if (!play.version.empty()) {
    const auto* version = title->version(play.version);
    const auto* selected = version ? title->playItem(*version) : nullptr;
    if (!selected || selected->id != play.item) return MovieTvError{Reason::NoVersions};
    if (!selected->playbackAllowed) return MovieTvError{Reason::PlaybackDenied};
  }
  // Reconnect supplies only the item, and an open may request a different version.
  auto destination = play;
  std::string_view copyVersion;
  if (saved->pending && !saved->pending->version.empty()) {
    destination.version = saved->pending->version;
    const auto copy = movies.recorded(destination);
    if (!hasOriginal(*title, destination, copy.get())) return reply;
    copyVersion = destination.version;
  }
  auto fresh = bookmark(play.item, cancel, &title->item, copyVersion);
  if (auto* error = std::get_if<MovieTvError>(&fresh)) return *error;
  const auto server = std::get<MovieTvBookmark>(fresh);
  applyBookmark(*title, server);
  const auto siblings = [&] { return siblingBaselines(*title, play.item, cancel); };
  const auto& abilities = client_.service().abilities;
  const auto rule = abilities.completion;
  const bool sharedCompletion = !abilities.versionEdits && (saved->siblings || title->playItems.size() > 1);
  const auto& pending = saved->pending;
  const bool changed = !same(server, saved->baseline);
  if (!pending || applied(rule, saved->baseline, *pending, server) ||
      (changed && (!server.changedMs || *server.changedMs >= pending->changedMs))) {
    if (state->watching) return reply;
    if (pending || changed || server.changedMs != saved->baseline.changedMs ||
        (saved->siblings && title->playItems.size() <= 1)) {
      saved->baseline = server;
      saved->pending.reset();
      if (title->playItems.size() <= 1) saved->siblings.reset();
      if (!movies.replace(play, *saved)) return reply;
    }
    if (sharedCompletion) refreshGroup(*account_, play, *title, siblings);
    return reply;
  }
  SiblingGuard guard;
  if (pending->finished && sharedCompletion) {
    if (!guard.acquire(*account_, *title, saved->siblings) || guard.busy(movies, play.server, saved->siblings))
      return reply;
    auto result = siblings();
    if (auto* error = std::get_if<MovieTvError>(&result)) return *error;
    const auto& now = std::get<MovieTvSiblings>(result);
    if (!now || state->watching || guard.busy(movies, play.server, saved->siblings)) return reply;
    for (const auto& [id, b] : *now) {
      const auto it = saved->siblings->find(id);
      if (it == saved->siblings->end()) return reply;
      if (b.positionMs || !same(it->second, b)) {
        saved->baseline = server;
        saved->pending.reset();
        saved->siblings = now;
        movies.replace(play, *saved);
        return reply;
      }
    }
  }
  const auto current = movies.progress(play);
  if (!current || current->revision != saved->revision || state->watching || cancel || !available() ||
      streamGeneration_ != account_->streamGeneration || guard.busy(movies, play.server, saved->siblings))
    return reply;
  auto error = client_.saveProgress(server_, origin_, destination, *pending, cancel);
  if (error && !copyVersion.empty() && error->reason == Reason::NoVersions) return *error;
  if (error && error->reason == Reason::Refused) {
    failed(*error, cancel);
    return *error;
  }
  // A lost reply can still mean a counted completion. Conversely even a
  // successful HTTP response need not mean a saved bookmark.
  auto after = bookmark(play.item, cancel, nullptr, copyVersion);
  if (auto* failure = std::get_if<MovieTvError>(&after)) {
    // A missing readback cannot turn a dispatched save into a quiet missing original.
    if (!copyVersion.empty() && error) {
      failed(*error, cancel);
      return *error;
    }
    if (!copyVersion.empty() && failure->reason == Reason::NoVersions) return MovieTvError{Reason::SaveFailed};
    return *failure;
  }
  // A later matching position cannot repair an ambiguous cut at save time.
  if (!copyVersion.empty() && error && error->reason == Reason::InvalidReply) return *error;
  const auto observed = std::get<MovieTvBookmark>(after);
  applyBookmark(*title, observed);
  if (applied(rule, server, *pending, observed)) {
    confirm(movies, play, *saved, observed, true);
    guard.locks.clear();
    if (pending->finished && sharedCompletion) refreshGroup(*account_, play, *title, siblings);
  } else if (error) {
    failed(*error, cancel);
    if (!copyVersion.empty()) return *error;
  }
  return reply;
}

MovieTvResult<MovieTvTitle> MovieTvAccess::edit(const MovieTvChange& change, Cancel cancel) {
  auto state = account_->title(change.item);
  std::lock_guard lock(state->writes);
  if (cancel || !available()) return MovieTvError{Reason::Unreachable};
  const MovieTvPlay play{server_.id, change.item};
  auto saved = account_->movies.progress(play);
  auto error = client_.change(server_, origin_, change, cancel);
  if (error && error->reason == Reason::Refused) return *error;
  auto reply = read(change.item, cancel);
  auto* title = std::get_if<MovieTvTitle>(&reply);
  auto* mark = std::get_if<MovieTvChange::Watched>(&change.value);
  if (!error && title && saved && mark) {
    auto result = bookmark(play.item, cancel, &title->item);
    if (auto* failure = std::get_if<MovieTvError>(&result)) return *failure;
    const auto observed = std::get<MovieTvBookmark>(result);
    applyBookmark(*title, observed);
    if (observed.watched == mark->value) {
      confirm(account_->movies, play, *saved, observed, true);
      refreshGroup(*account_, play, *title, [&] { return siblingBaselines(*title, play.item, cancel); });
    }
  }
  if (error) return *error;
  return reply;
}

// One intentional open. A streamed watch can continue on a reverified
// route. A downloaded title that goes offline finishes locally, even
// if the same account reconnects before Stop.
class MovieTvWatch {
  using Input = MovieTvAccess::WatchInput;

 public:
  MovieTvWatch(std::shared_ptr<MovieTvAccount> account, std::weak_ptr<MovieTvAccess> source,
               MovieTvPlay play, double duration, Input input)
      : account_(std::move(account)), play_(std::move(play)), duration_(duration), input_(input),
        title_(account_->title(play_.item)), source_(std::move(source)), generation_(account_->streamGeneration) {}

  void stage(const Report& event) {
    auto saved = account_->movies.progress(play_);
    if (event.event == Event::Start) {
      ++title_->watching;
      if (!saved) route_ = input_ == Input::Stream ? Route::Stream : Route::Offline;
      else if (saved->pending) route_ = Route::Offline;
    }
    if (!saved) return;
    auto edit = sample(event);
    if (!edit) return;
    // The server already has it, as at each report while paused. A stop still
    // saves it, so reconnecting asks the server where it is now.
    if (event.event != Event::Stop && !saved->pending && !edit->finished &&
        saved->baseline.positionMs == edit->positionMs) return;
    using namespace std::chrono;
    edit->changedMs = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    while (saved) {
      if (saved->pending && saved->pending->version == edit->version && saved->pending->positionMs == edit->positionMs &&
          saved->pending->finished == edit->finished) {
        if (saved->pending->durationMs == edit->durationMs) return;
        edit->changedMs = saved->pending->changedMs;
      }
      saved->pending = edit;
      if (account_->movies.replace(play_, *saved)) return;
      saved = account_->movies.progress(play_);
    }
  }

  void send(const Report& event, Cancel cancel) {
    auto source = route_ == Route::Stream ? account_->current() : source_.lock();
    if (source && source->streamGeneration_ != generation_) source.reset();
    bool deferred = route_ == Route::Offline;
    if (!deferred) {
      std::lock_guard lock(title_->writes);
      deferred = !source || !source->available() || generation_ != account_->streamGeneration || cancel;
      if ((deferred || !deliver(*source, event, cancel)) && route_ == Route::Live) route_ = Route::Offline;
    }
    if (event.event != Event::Stop) return;
    const auto remaining = --title_->watching;
    // A failed live copy Stop has already had its readback. Don't queue an
    // unbound refresh of a missing or replaced file.
    if (input_ == Input::Copy && !deferred && route_ == Route::Offline) return;
    auto current = account_->current();
    if (!current || cancel || current->streamGeneration_ != generation_) return;
    // Do not immediately follow a failed live Stop with a second write.
    if (!remaining && deferred) {
      auto reply = current->detail(play_, cancel);
      const auto* title = std::get_if<MovieTvTitle>(&reply);
      if (input_ == Input::Copy) {
        const auto copy = account_->movies.recorded(play_);
        if (!title || !hasOriginal(*title, play_, copy.get())) return;
      }
    } else if (!remaining && event.finished && route_ == Route::Live) {
      refreshCompletedGroup(*current, cancel);
    }
    if (!cancel && current->available()) current->queue({play_.item, {}});
  }

 private:
  const std::shared_ptr<MovieTvAccount> account_;
  const MovieTvPlay play_;
  const double duration_;
  const Input input_;
  const std::shared_ptr<MovieTvAccount::Title> title_;
  const std::weak_ptr<MovieTvAccess> source_;
  const uint64_t generation_;
  enum class Route { Stream, Live, Offline };
  Route route_ = Route::Live;

  std::optional<MovieTvEdit> sample(const Report& event) const {
    if (!event.position && !event.finished) return {};
    const auto length = std::llround(event.duration.value_or(duration_) * 1000);
    if (length <= 0) return {};
    const auto ms = event.finished ? length : std::min(length, std::llround(*event.position * 1000));
    MovieTvEdit edit{ms, length, 0, event.finished};
    if (input_ == Input::Copy) edit.version = play_.version;
    return edit;
  }

  void refreshCompletedGroup(MovieTvAccess& source, Cancel cancel) {
    std::lock_guard lock(title_->writes);
    auto saved = account_->movies.progress(play_);
    if (!saved || !saved->siblings || saved->pending || title_->watching) return;
    auto reply = source.read(play_.item, cancel);
    if (auto* title = std::get_if<MovieTvTitle>(&reply)) {
      if (input_ == Input::Copy) {
        const auto copy = account_->movies.recorded(play_);
        if (!hasOriginal(*title, play_, copy.get())) return;
      }
      MovieTvAccess::applyBookmark(*title, saved->baseline);
      refreshGroup(*account_, play_, *title, [&] { return source.siblingBaselines(*title, play_.item, cancel); });
    }
  }

  // Only the server reports change at a file boundary. The checkpoint,
  // title lock and refresh all belong to the same intentional open.
  std::optional<MovieTvError> notify(MovieTvAccess& source, const Report& event, Cancel cancel) {
    if (input_ == Input::Copy) {
      auto copy = play_;
      copy.offlineOnly = true;
      auto report = event;
      if (report.finished && !report.duration && duration_ > 0) report.duration = duration_;
      return source.client_.report(source.server_, source.origin_, copy, report, cancel);
    }
    const auto send = [&](const Report& r) {
      return source.client_.report(source.server_, source.origin_, play_, r, cancel);
    };
    if (!event.departing) return send(event);
    const auto& old = *event.departing;
    Report stop{Event::Stop, old.paused, old.position, event.duration, false, old.target};
    auto error = send(stop);
    if (cancel || !source.available() || (error && error->reason == Reason::Refused)) return error;
    Report start{Event::Start, event.paused, event.position, event.duration, false, event.target};
    return send(start);
  }

  bool deliver(MovieTvAccess& source, const Report& event, Cancel cancel) {
    const auto& movies = account_->movies;
    const auto saved = movies.progress(play_);
    // Copies opened from a server row and from Offline need the same
    // identity and baseline checks under the reconciliation lock.
    if (input_ == Input::Copy && event.event == Event::Start) {
      auto reply = source.read(play_.item, cancel);
      const auto* title = std::get_if<MovieTvTitle>(&reply);
      const auto copy = movies.recorded(play_);
      if (!saved || !title || !copy || !hasOriginal(*title, play_, copy.get())) return false;
      auto fresh = source.bookmark(play_.item, cancel, &title->item, play_.version);
      const auto* b = std::get_if<MovieTvBookmark>(&fresh);
      if (!b || !same(saved->baseline, *b)) return false;
    }
    auto error = notify(source, event, cancel);
    if (error && error->reason == Reason::Refused) {
      source.failed(*error, cancel);
      return false;
    }
    auto edit = sample(event);
    const auto rule = source.client_.service().abilities.completion;
    const bool start = event.event == Event::Start && rule == Completion::WatchedAtZero;
    if (!saved || (!edit && !start)) {
      if (error) source.failed(*error, cancel);
      return !error;
    }
    const auto copyVersion = input_ == Input::Copy ? std::string_view(play_.version) : std::string_view{};
    auto reply = source.bookmark(play_.item, cancel, nullptr, copyVersion);
    const auto* observed = std::get_if<MovieTvBookmark>(&reply);
    if (!observed) {
      if (input_ != Input::Copy) return !error;
      if (error) source.failed(*error, cancel);
      return false;
    }
    if (edit && applied(rule, saved->baseline, *edit, *observed)) {
      const bool latest = saved->pending && saved->pending->version == edit->version &&
                          saved->pending->positionMs == edit->positionMs &&
                          saved->pending->finished == edit->finished;
      if (saved->pending || !same(saved->baseline, *observed)) confirm(movies, play_, *saved, *observed, latest);
    } else if (error && input_ == Input::Copy) {
      source.failed(*error, cancel);
    } else if (start && !error && saved->baseline.playCount && observed->playCount &&
               *observed->playCount == *saved->baseline.playCount + 1 &&
               observed->positionMs == saved->baseline.positionMs && observed->watched == saved->baseline.watched) {
      // Start can count a play before the first known position is saved.
      confirm(movies, play_, *saved, *observed, false);
    }
    return !error;
  }
};

void MovieTvAccess::watch(MovieTvPlayback& playback, const std::shared_ptr<MovieTvAccount>& account,
                          std::weak_ptr<MovieTvAccess> source, const MovieTvPlay& play,
                          const MovieTvItem& navigation, double duration, WatchInput input) {
  auto watch = std::make_shared<MovieTvWatch>(account, std::move(source), play, duration, input);
  playback.checkpoint = [watch](const Report& event) { watch->stage(event); };
  playback.report = [watch](const Report& event, Cancel cancel) { watch->send(event, cancel); };
  if (navigation.playlist || navigation.type == MovieTvItem::Type::Episode) {
    if (navigation.playlist) playback.occurrence.position = navigation.playlist->position;
    else playback.occurrence = {0, 0, play.episodes ? play.episodes->season : navigation.seasonId,
                               navigation.id, navigation.episode};
    playback.neighbor = [account, item = navigation, list = play.episodes, server = play.server, input]
        (int steps, Cancel cancel, const MovieTvOrder& order) -> MovieTvPlayback::Neighbor {
      MovieTvPlayback::Neighbor next = MovieTvError{Reason::Unreachable};
      if (auto a = account->current()) next = a->step(item, list, steps, cancel, order);
      const auto* error = std::get_if<MovieTvError>(&next);
      if (!error || error->reason != Reason::Unreachable || cancel ||
          input != WatchInput::Copy || item.playlist || order.seed) return next;
      const auto saved = account->movies.neighbor(server, item, steps);
      if (!saved) return next;
      auto opened = local(account, *saved, cancel);
      if (auto* failure = std::get_if<MovieTvError>(&opened)) return *failure;
      return std::get<OpenRequest>(std::move(opened));
    };
  }
}
