// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_stack.h"

using Source = MovieTvQuery::Source;

namespace {

// A detail reply doesn't carry the role or occurrence of a search or
// playlist row. Keep those in place, even for a sibling of the open cut.
void refreshRow(MovieTvItem& row, const MovieTvItem& item) {
  if (row.type != item.type || row.id != item.id) return;
  row.watched = item.watched;
  row.favorite = item.favorite;
  row.position = item.position;
  row.playCount = item.playCount;
  row.userRating = item.userRating;
  row.playbackAllowed = item.playbackAllowed;
  row.progressChangedMs = item.progressChangedMs;
}

template <class Apply>
void eachItem(const MovieTvUpdate& update, Apply apply) {
  apply(update.item);
  if (update.show) apply(*update.show);
  for (const auto& cut : update.playItems)
    if (cut.second.id != update.item.id) apply(cut.second);
}

}  // namespace

void MovieTvStack::Search::submit() {
  const auto start = typed.find_first_not_of(" \t\r\n");
  sent = start == std::string::npos ? "" : typed.substr(start, typed.find_last_not_of(" \t\r\n") - start + 1);
  typed = sent;
  paging = {};
  if (sent.empty()) results = Empty{};
  else results = Waiting{};
}

bool MovieTvStack::Search::update(const MovieTvBrowse& browse) {
  if (std::holds_alternative<Waiting>(results)) {
    results = std::make_unique<Job>([fetch = browse.search, text = sent](const auto& cancel) {
      return fetch(text, 24, cancel);
    });
  }
  auto* job = std::get_if<std::unique_ptr<Job>>(&results);
  MovieTvResult<std::vector<MovieTvShelf>> reply;
  if (!job || !(*job)->take(reply)) return false;
  if (auto* error = std::get_if<MovieTvError>(&reply)) results = *error;
  else results = MovieTvHome{{}, std::get<std::vector<MovieTvShelf>>(std::move(reply))};
  return true;
}

void MovieTvStack::Search::refresh(const MovieTvUpdate& update) {
  auto* home = std::get_if<MovieTvHome>(&results);
  if (!home) return;
  for (auto& shelf : home->shelves)
    for (auto& row : shelf.items) {
      if (update.seriesWatchChanged && row.type == MovieTvItem::Type::Episode &&
          row.showId == update.item.id) {
        // Reissue the bounded search on return, not a detail call per episode.
        results = Waiting{};
        return;
      }
      eachItem(update, [&](const auto& item) { refreshRow(row, item); });
    }
}

MovieTvStack::MovieTvStack() { start({}, {}); }

void MovieTvStack::start(std::string name, MovieTvBrowse browse) {
  path_.clear();
  path_.push_back({std::move(name), Home{}});
  browse_ = std::move(browse);
}

const std::string& MovieTvStack::library() const {
  static const std::string none;
  for (const auto& entry : path_)
    if (const auto* grid = std::get_if<Grid>(&entry.screen); grid && grid->list.query().source == Source::Library)
      return grid->list.query().id;
  return none;
}

void MovieTvStack::open(const MovieTvLibrary& library, const std::string& sort, bool descending) {
  using Library = MovieTvLibrary::Type;
  open(library.title, {Source::Library, library.id, sort, descending});
  std::get<Grid>(top().screen).folders = library.type == Library::Folders || library.type == Library::Mixed;
}

void MovieTvStack::open(std::string name, MovieTvQuery query) {
  path_.push_back({std::move(name), Grid{MovieTvList(browse_, std::move(query))}});
}

void MovieTvStack::credits(std::string name, const std::vector<MovieTvItem>& people) {
  path_.push_back({std::move(name), Grid{MovieTvList(people)}});
}

void MovieTvStack::search(std::string name) {
  path_.push_back({std::move(name), Search{}});
}

MovieTvQuery MovieTvQuery::related(const MovieTvItem& item, bool includeEpisodes) {
  MovieTvQuery query{item.type == MovieTvItem::Type::Person ? Source::Person : Source::Tag, item.id};
  query.name = item.title;
  query.section = item.section;
  query.tagKind = item.tagKind;
  query.includeEpisodes = includeEpisodes;
  return query;
}

void MovieTvStack::open(const MovieTvItem& item) {
  using Type = MovieTvItem::Type;
  if (item.type == Type::Unsupported) return;
  if (item.type == Type::Folder) return open(item.title, {Source::Folder, item.id});
  if (item.type == Type::Playlist) return open(item.title, {Source::Playlist, item.id});
  if (item.type == Type::Collection) return open(item.title, {Source::Collection, item.id});
  if (item.type == Type::Person || item.type == Type::Tag)
    return open(item.title, MovieTvQuery::related(item));
  path_.push_back({item.title, Detail{item}, 0, item.id, item.playlist});
  fetch(std::get<Detail>(top().screen));
}

void MovieTvStack::back(size_t level) {
  if (level < path_.size()) path_.erase(path_.begin() + level + 1, path_.end());
}

void MovieTvStack::leave(double position) {
  top().position = position;
  auto& screen = top().screen;
  if (auto* grid = std::get_if<Grid>(&screen)) {
    grid->list.cancel();
    grid->filters.close();
  }
  if (auto* search = std::get_if<Search>(&screen)) {
    search->typed = search->sent;
    if (std::holds_alternative<std::unique_ptr<Search::Job>>(search->results)) search->results = Search::Waiting{};
  }
  if (auto* film = std::get_if<MovieTvFilm>(&screen)) {
    if (film->reviewing()) top().position = film->returnPosition;
    film->deletion = {};
    film->choosing = false;
  }
  if (auto* show = std::get_if<MovieTvShow>(&screen)) show->cancel();
  if (auto* detail = std::get_if<Detail>(&screen))
    if (std::holds_alternative<std::unique_ptr<Detail::Job>>(detail->load))
      detail->load = Detail::Waiting{};
}

void MovieTvStack::fetch(Detail& detail) {
  const auto& item = detail.initial;
  const auto id = item.showId.empty() ? item.id : item.showId;
  detail.load = std::make_unique<Detail::Job>([title = browse_.title, id](const auto& cancel) {
    return title(id, cancel);
  });
}

void MovieTvStack::retry() {
  if (auto* search = std::get_if<Search>(&top().screen)) search->results = Search::Waiting{};
  if (auto* detail = std::get_if<Detail>(&top().screen)) fetch(*detail);
  if (auto* grid = std::get_if<Grid>(&top().screen)) grid->list.retry();
}

std::optional<MovieTvDeleteTarget> MovieTvFilm::deleteTarget(const std::string& server) const {
  const auto* v = version();
  if (!v || !v->canDelete || v->id.empty() || v->parts.size() != 1 || title.item.id.empty()) return {};
  const auto& part = v->parts.front();
  if (part.id.empty() || part.name.empty() || !part.bytes) return {};
  const auto* item = title.playItem(*v);
  if (!item || item->id.empty() || item->title.empty() ||
      (item->type != MovieTvItem::Type::Movie && item->type != MovieTvItem::Type::Episode)) return {};
  for (const auto& other : title.versions) {
    if (&other == v) continue;
    if (other.id == v->id) return {};
    for (const auto& file : other.parts)
      if (file.id == part.id) return {};
  }
  return MovieTvDeleteTarget{server, title.item.id, item->id, v->id};
}

bool MovieTvFilm::matches(const MovieTvDeleteReview& review) const {
  const auto& target = review.target;
  if (!(deleteTarget(target.server) == target)) return false;
  const auto& p = review.plan;
  if (p.scope == MovieTvDeletePlan::Scope::PossibleFolder && title.versions.size() != 1) return false;
  const auto& item = *title.playItem(*version());
  const auto& part = version()->parts.front();
  return p.item.id == item.id && p.item.type == item.type && p.item.title == item.title &&
         p.item.section == item.section && p.item.year == item.year && p.item.showTitle == item.showTitle &&
         p.item.showId == item.showId && p.item.seasonId == item.seasonId &&
         p.item.season == item.season && p.item.episode == item.episode &&
         p.version == version()->id && p.part == part.id && p.bytes == part.bytes &&
         p.video.substr(p.video.find_last_of("/\\") + 1) == part.name;
}

void MovieTvStack::review(const MovieTvDeleteTarget& target, double position) {
  auto* film = std::get_if<MovieTvFilm>(&top().screen);
  if (!film || film->reviewing() || !browse_.prepareDelete) return;
  if (!(film->deleteTarget(target.server) == target)) return;
  film->choosing = false;
  film->returnPosition = position;
  top().position = 0;
  film->deletion = std::make_unique<MovieTvFilm::Check>([fetch = browse_.prepareDelete, target](const auto& cancel) {
    return fetch(target, cancel);
  });
}

bool MovieTvFilm::updateDelete() {
  auto* job = std::get_if<std::unique_ptr<Check>>(&deletion);
  MovieTvResult<MovieTvReview> reply;
  if (!job || !(*job)->take(reply)) return false;
  if (auto* error = std::get_if<MovieTvError>(&reply)) deletion = *error;
  else if (auto review = std::get<MovieTvReview>(reply); review && matches(*review))
    deletion = std::move(review);
  else deletion = MovieTvError{MovieTvError::Reason::DeleteChanged};
  if (const auto* error = std::get_if<MovieTvError>(&deletion);
      error && (error->reason == MovieTvError::Reason::DeleteDenied ||
                error->reason == MovieTvError::Reason::DeleteChanged)) {
    for (auto& v : title.versions) v.canDelete = false;  // require a fresh detail
  }
  return true;
}

void MovieTvStack::invalidate(const MovieTvDeleteTarget& target) {
  // A deletion shifts every later page and playlist occurrence. Rebuild
  // from each saved query, including its filters, on the next visit.
  for (auto it = path_.begin(); it != path_.end(); ++it) {
    auto& screen = it->screen;
    if (auto* grid = std::get_if<Grid>(&screen)) {
      if (grid->list.query().source == Source::Credits) continue;
      grid->list = MovieTvList(browse_, grid->list.query());
      grid->filters = {};
      grid->landed.reset();
    } else if (auto* search = std::get_if<Search>(&screen)) {
      if (!search->sent.empty()) search->results = Search::Waiting{};
    } else if (auto* show = std::get_if<MovieTvShow>(&screen)) {
      MovieTvItem at{MovieTvItem::Type::Season, show->episodes().query().id};
      at.showId = show->title.item.id;
      it->tags.reset();
      screen = Detail{std::move(at)};
    } else if (const auto* film = std::get_if<MovieTvFilm>(&screen); film || std::holds_alternative<Detail>(screen)) {
      const auto& id = film ? film->title.item.id : it->selected;
      if (id == target.row || id == target.item) {
        path_.erase(it, path_.end());
        break;
      }
    }
  }
}

void MovieTvStack::refresh(const MovieTvUpdate& update) {
  for (auto& entry : path_) {
    if (auto* grid = std::get_if<Grid>(&entry.screen)) {
      eachItem(update, [&](const auto& item) { grid->list.refresh(item); });
    } else if (auto* search = std::get_if<Search>(&entry.screen)) {
      search->refresh(update);
    } else if (auto* film = std::get_if<MovieTvFilm>(&entry.screen)) {
      auto& title = film->title;
      eachItem(update, [&](const auto& item) { refreshRow(title.item, item); });
      for (auto& [version, row] : title.playItems) {
        if (row.id == update.item.id) refreshRow(row, update.item);
        else if (auto it = update.playItems.find(version); it != update.playItems.end())
          refreshRow(row, it->second);
      }
    } else if (auto* show = std::get_if<MovieTvShow>(&entry.screen)) {
      show->refresh(update);
    }
  }
}

bool MovieTvStack::update() {
  auto& screen = top().screen;
  if (auto* film = std::get_if<MovieTvFilm>(&screen)) return film->updateDelete();
  if (auto* grid = std::get_if<Grid>(&screen)) {
    const bool changed = grid->filters.update();
    return grid->list.update() || changed;
  }
  if (auto* search = std::get_if<Search>(&screen)) return search->update(browse_);
  if (auto* show = std::get_if<MovieTvShow>(&screen)) return show->update();
  auto* detail = std::get_if<Detail>(&screen);
  if (!detail) return false;
  if (std::holds_alternative<Detail::Waiting>(detail->load)) fetch(*detail);
  auto* job = std::get_if<std::unique_ptr<Detail::Job>>(&detail->load);
  MovieTvResult<MovieTvTitle> reply;
  if (!job || !(*job)->take(reply)) return false;
  if (auto* error = std::get_if<MovieTvError>(&reply)) {
    detail->load = *error;
    return true;
  }
  auto& title = std::get<MovieTvTitle>(reply);
  top().name = title.item.title;
  if (title.item.type == MovieTvItem::Type::Show)
    screen = MovieTvShow(std::move(title), browse_, std::move(detail->initial));
  else
    screen = MovieTvFilm{std::move(title)};
  return true;
}
