#include "movietv_access.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {
using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;
using Event = PlaybackReporter::Event;
using Report = PlaybackReporter::Report;

bool same(const MovieTvBookmark& a, const MovieTvBookmark& b) {
  return a.positionMs == b.positionMs && a.watched == b.watched && a.playCount == b.playCount;
}

// The server can retain the title after deleting the media. A local
// bookmark still works, but it no longer has a remote destination.
bool hasOriginal(const MovieTvTitle& title, const std::string& version) {
  for (const auto& v : title.versions) {
    if (v.id != version || v.parts.size() != 1) continue;
    const auto* item = title.playItem(v);
    return item && item->id == title.item.id;
  }
  return false;
}

bool applied(const MovieTvBookmark& before, const MovieTvEdit& edit, const MovieTvBookmark& now) {
  if (!edit.finished) return now.positionMs == edit.positionMs;
  if (!now.watched || now.positionMs) return false;
  if (before.playCount && now.playCount) return *now.playCount > *before.playCount;
  return !before.watched;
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

std::optional<MovieTvEdit> sample(const Report& event, double duration) {
  if (!event.position && !event.finished) return {};
  const auto length = std::llround(event.duration.value_or(duration) * 1000);
  if (length <= 0) return {};
  const auto ms = event.finished ? length : std::min(length, std::llround(*event.position * 1000));
  return MovieTvEdit{ms, length, 0, event.finished};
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
  if (cancel || !available()) return MovieTvError{Reason::Unreachable};
  auto result = checked(client_.title(server_, origin_, *home_, item, cancel), cancel);
  if (refused) return MovieTvError{Reason::Refused};
  if (cancel || disconnected_) return MovieTvError{Reason::Unreachable};
  if (auto* title = std::get_if<MovieTvTitle>(&result); title && title->item.id != item)
    return MovieTvError{Reason::InvalidReply};
  return result;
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
  if (saved->pending && !saved->pending->version.empty() && !hasOriginal(*title, saved->pending->version))
    return reply;
  const auto server = movieTvBookmark(title->item);
  const auto& pending = saved->pending;
  const bool changed = !same(server, saved->baseline);
  if (!pending || applied(saved->baseline, *pending, server) ||
      (changed && (!server.changedMs || *server.changedMs >= pending->changedMs))) {
    if (pending || changed || server.changedMs != saved->baseline.changedMs) {
      saved->baseline = server;
      saved->pending.reset();
      movies.replace(play, *saved);
    }
    return reply;
  }
  const auto current = movies.progress(play);
  if (!current || current->revision != saved->revision || state->watching || cancel || !available()) return reply;
  auto error = client_.saveProgress(server_, origin_, play, *pending, cancel);
  if (error && error->reason == Reason::Refused) failed(*error, cancel);
  // A lost reply can still mean a counted completion. Conversely even a
  // successful HTTP response need not mean a saved bookmark.
  auto after = read(play.item, cancel);
  if (auto* fresh = std::get_if<MovieTvTitle>(&after)) {
    const auto observed = movieTvBookmark(fresh->item);
    if (applied(server, *pending, observed)) confirm(movies, play, *saved, observed, true);
    else if (error) failed(*error, cancel);
  }
  return after;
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
  if (!error && title && saved && mark && title->item.watched == mark->value)
    confirm(account_->movies, play, *saved, movieTvBookmark(title->item), true);
  if (error) return *error;
  return reply;
}

// One intentional open. A streamed watch can continue on a reverified
// route. A downloaded title that goes offline finishes locally, even
// if the same account reconnects before Stop.
class MovieTvWatch {
 public:
  MovieTvWatch(std::shared_ptr<MovieTvAccount> account, std::weak_ptr<MovieTvAccess> source,
               MovieTvPlay play, double duration)
      : account_(std::move(account)), play_(std::move(play)), duration_(duration),
        title_(account_->title(play_.item)), source_(std::move(source)), generation_(account_->streamGeneration) {}

  void stage(const Report& event) {
    auto saved = account_->movies.progress(play_);
    if (event.event == Event::Start) {
      ++title_->watching;
      if (!saved && !play_.offlineOnly) route_ = Route::Stream;
      else if (saved && saved->pending) route_ = Route::Offline;
    }
    if (!saved) return;
    auto edit = sample(event, duration_);
    if (!edit) return;
    if (play_.offlineOnly) edit->version = play_.version;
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
    const bool deferred = route_ == Route::Offline;
    if (!deferred) {
      std::lock_guard lock(title_->writes);
      const bool sent = source && source->available() && !cancel && deliver(*source, event, cancel);
      if (!sent && route_ == Route::Live) route_ = Route::Offline;
    }
    if (event.event != Event::Stop) return;
    const auto remaining = --title_->watching;
    auto current = account_->current();
    if (!current || cancel) return;
    if (route_ == Route::Stream && current->streamGeneration_ != generation_) return;
    // Do not immediately follow a failed live Stop with a second write.
    if (!remaining && (deferred || current != source)) {
      auto reply = current->detail(play_, cancel);
      auto* title = std::get_if<MovieTvTitle>(&reply);
      if (play_.offlineOnly && (!title || !hasOriginal(*title, play_.version))) return;
    }
    if (!cancel && current->available()) current->queue({play_.item, {}});
  }

 private:
  const std::shared_ptr<MovieTvAccount> account_;
  const MovieTvPlay play_;
  const double duration_;
  const std::shared_ptr<MovieTvAccount::Title> title_;
  const std::weak_ptr<MovieTvAccess> source_;
  const uint64_t generation_;
  enum class Route { Stream, Live, Offline };
  Route route_ = Route::Live;

  bool deliver(MovieTvAccess& source, const Report& event, Cancel cancel) {
    const auto& movies = account_->movies;
    const auto saved = movies.progress(play_);
    // An Offline row opened without a server read. Before the first live
    // write, verify its baseline under the same lock as reconciliation.
    // On conflict keep staging locally and let detail() decide at Stop.
    if (play_.offlineOnly && event.event == Event::Start) {
      auto reply = source.read(play_.item, cancel);
      const auto* title = std::get_if<MovieTvTitle>(&reply);
      if (!saved || !title || !hasOriginal(*title, play_.version) ||
          !same(saved->baseline, movieTvBookmark(title->item))) return false;
    }
    auto error = source.client_.report(source.server_, source.origin_, play_, event, cancel);
    if (error) source.failed(*error, cancel);
    auto edit = sample(event, duration_);
    if (!saved || !edit) return true;
    auto reply = source.read(play_.item, cancel);
    auto* title = std::get_if<MovieTvTitle>(&reply);
    if (!title) return !error;
    const auto observed = movieTvBookmark(title->item);
    if (applied(saved->baseline, *edit, observed)) {
      const bool latest = saved->pending && saved->pending->positionMs == edit->positionMs &&
                          saved->pending->finished == edit->finished;
      confirm(movies, play_, *saved, observed, latest);
    }
    return !error;
  }
};

void MovieTvAccess::watch(MovieTvPlayback& playback, const std::shared_ptr<MovieTvAccount>& account,
                          std::weak_ptr<MovieTvAccess> source, const MovieTvPlay& play,
                          const MovieTvItem& item, double duration) {
  auto watch = std::make_shared<MovieTvWatch>(account, std::move(source), play, duration);
  playback.checkpoint = [watch](const Report& event) { watch->stage(event); };
  playback.report = [watch](const Report& event, Cancel cancel) { watch->send(event, cancel); };
  if (item.playlist || item.type == MovieTvItem::Type::Episode) {
    if (item.playlist) playback.occurrence.position = item.playlist->position;
    else playback.occurrence = {0, 0, play.episodes ? play.episodes->season : item.seasonId, item.id, item.episode};
    playback.neighbor = [account, item, list = play.episodes](int steps, Cancel cancel, const MovieTvOrder& order)
        -> MovieTvPlayback::Neighbor {
      if (auto a = account->current()) return a->step(item, list, steps, cancel, order);
      return MovieTvError{Reason::Unreachable};
    };
  }
}
