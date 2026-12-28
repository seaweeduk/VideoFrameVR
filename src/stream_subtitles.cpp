// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_switch.h"

#include "file_util.h"
#include "strings.h"
#include "video_player.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace {
using Action = StreamChange::Search::Action;
using Phase = StreamView::Search::Phase;
using Source = SubtitleSearch::Source;
using Error = SubtitleSearch::Error;
using Native = MovieTvAbilities::Subtitles;

bool languageCode(const std::string& code) {
  const auto dash = code.find('-');
  const auto letters = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  const auto length = std::min(dash, code.size());
  if (length < 2 || length > 3 || !std::all_of(code.begin(), code.begin() + length, letters)) return false;
  return dash == code.npos || ((code.size() == dash + 3 || code.size() == dash + 5) &&
                              std::all_of(code.begin() + dash + 1, code.end(), letters));
}

bool label(const std::string& text, size_t limit) {
  return text.size() <= limit && validUtf8(text) &&
         std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool localFile(const SubtitleFile& file) {
  constexpr std::string_view prefix = "/proc/self/fd/";
  return file.backing && file.url.compare(0, prefix.size(), prefix) == 0 && file.url.size() > prefix.size() &&
         file.url.find_first_not_of("0123456789", prefix.size()) == file.url.npos;
}

void removeOnDemandRow(StreamChoices& choices, const MovieTvVersion& version) {
  auto& rows = choices.subtitles;
  for (const auto& t : version.parts.front().tracks) {
    if (!t.onDemand) continue;
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) { return row.id == t.id; }),
               rows.end());
  }
}
}  // namespace

// A selected separate file can be switched locally even on converted
// video. A subtitle in the picture needs a new decision without it.
bool StreamSwitch::burned(const PreparedStream& input) {
  if (!input.load.refreshOnWake || !input.request.selection.subtitle) return false;
  if (input.load.tracks)
    for (const auto& file : input.load.tracks->external)
      if (file.streamId == input.request.selection.subtitle) return false;
  return true;
}

void StreamSwitch::initSearch() {
  if (provider_.version->parts.size() != 1 || !provider_.subtitles->find ||
      active_.request.part != provider_.version->parts.front().id) return;
  search_ = std::make_unique<Search>();
  auto& v = search_->view;
  v.revision = 1;
  v.native = provider_.subtitles->native;
  v.direct = provider_.subtitles->direct && (!provider_.subtitles->directFallbackOnly || v.native == Native::None);
  v.language = shownLanguageCode();
  for (const auto& sub : active_.choices.subtitles)
    if (sub.id == accepted_.subtitle && languageCode(sub.language) && sub.language != "und")
      v.language = sub.language;
  std::replace(v.language.begin(), v.language.end(), '_', '-');
  // A previous Plex search result is already buffered. Keep it available
  // across Off and quality changes even if a later PUT replaces its id.
  if (v.native != Native::ViewerSelection || !active_.load.tracks) return;
  for (const auto& track : provider_.version->parts.front().tracks) {
    if (!track.onDemand) continue;
    for (auto& file : active_.load.tracks->external) {
      if (file.streamId != track.id) continue;
      file.searchId = std::to_string(++search_->nextId);
      search_->retained = file;
      v.retained = StreamTrack{file.searchId, track.name, track.language, track.codec, {}};
      v.selected = file.selected;
      active_.request.viewerPick = true;
      if (file.selected) {
        active_.request.chooseSubtitle({});
        accepted_.subtitle.reset();
      }
      removeOnDemandRow(active_.choices, *provider_.version);
      return;
    }
  }
}

void StreamSwitch::searchUpdate() {
  ++search_->view.revision;
  publish();
}

void StreamSwitch::discardTrial(VideoPlayer& player, bool restore) {
  auto& s = *search_;
  if (!s.job && !s.trial) return;
  if (attaching()) pending_.reset();
  if (s.trial) player.cancelSubtitlePick();
  s.job.reset();
  s.trial.reset();
  if (restore && s.displacedBurn && connected()) {
    // The new detail can reuse the old burn's id for a different track.
    auto& prior = *s.displacedBurn;
    prior.audioChosen = false;
    prior.restored.audio.reset();
    prior.chooseSubtitle(prior.selection.subtitle);
    if (streamTarget(prior, *provider_.version)) {
      if (!pending_) pending_ = Pending{active_.request, save_};
      if (pending_->tracks != TrackChange::Audio) pending_->tracks = TrackChange::SubtitleOnly;
      pending_->intent.chooseSubtitle(prior.selection.subtitle);
      pending_->intent.reason = StreamRequest::Reason::Change;
      pending_->work.emplace<std::monostate>();
    }
  }
  s.displacedBurn.reset();
  s.view.pending.clear();
  s.view.phase = s.matches.hits ? Phase::Results : Phase::Idle;
  searchUpdate();
}

void StreamSwitch::leave(VideoPlayer& player) {
  cancel();
  if (search_) discardTrial(player, false);
}

void StreamSwitch::searchChange(const StreamChange::Search& change, VideoPlayer& player) {
  if (!search_ || change.revision != search_->view.revision || stage_ == Stage::Ended || player.failed()) return;
  auto& s = *search_;
  auto& v = s.view;
  const auto& value = change.value;
  if (change.action == Action::Cancel) {
    if (value.empty()) discardTrial(player, true);
    return;
  }
  if (change.action == Action::Pick) {
    if (value.empty() || value == v.pending) return;
    const bool retained = v.retained && v.retained->id == value;
    const auto row = std::find_if(v.rows.begin(), v.rows.end(), [&](const StreamTrack& t) { return t.id == value; });
    if (!retained && (row == v.rows.end() || !s.matches.fetch)) return;
    discardTrial(player, true);
    v.error.reset();
    v.pending = value;
    if (retained) {
      s.trial = s.retained;
      v.phase = Phase::Applying;
    } else {
      const auto index = s.order[row - v.rows.begin()];
      if (v.native == Native::ViewerSelection && v.source == Source::Server) {
        // Pin Off or the current server default before the account changes.
        const auto pin = [](StreamRequest& request) {
          if (!request.subtitleChosen) request.chooseSubtitle(request.selection.subtitle);
          request.viewerPick = true;
        };
        pin(active_.request);
        if (pending_ && !pending_->intent.viewerPick) {
          pin(pending_->intent);
          pending_->work.emplace<std::monostate>();
        }
      }
      v.phase = Phase::Fetching;
      s.job = std::make_unique<MovieTvJob<Search::Reply>>(
          [fetch = s.matches.fetch, index](const auto& cancel) -> Search::Reply {
            auto result = fetch(index, cancel);
            if (auto* error = std::get_if<Error>(&result)) return *error;
            return std::get<SubtitleFile>(std::move(result));
          });
    }
  } else {
    const auto& service = provider_.subtitles;
    if (change.action == Action::Language) {
      if (!languageCode(value) || value == v.language) return;
      discardTrial(player, true);
      v.language = value;
      v.source.reset();
      v.phase = Phase::Idle;
    } else {
      if (!value.empty() || s.job || s.trial) return;
      if (change.action == Action::Native && v.native != Native::None) v.source = Source::Server;
      else if (change.action == Action::Direct && v.direct) v.source = Source::Direct;
      else return;
      v.phase = Phase::Searching;
      s.job = std::make_unique<MovieTvJob<Search::Reply>>(
          [service, source = *v.source, part = active_.request.part, language = v.language]
          (const auto& cancel) -> Search::Reply {
            auto result = service->find(source, part, language, cancel);
            if (auto* error = std::get_if<Error>(&result)) return *error;
            return std::get<SubtitleSearch::Matches>(std::move(result));
          });
    }
    s.matches = {};
    s.order.clear();
    v.rows.clear();
    v.error.reset();
    v.direct = service->direct && (!service->directFallbackOnly || v.native == Native::None || v.source == Source::Direct);
  }
  searchUpdate();
}

void StreamSwitch::searchResult(Search::Reply reply) {
  auto& s = *search_;
  auto& v = s.view;
  if (auto* matches = std::get_if<SubtitleSearch::Matches>(&reply); matches && matches->hits && matches->fetch) {
    s.matches = std::move(*matches);
    const auto& hits = *s.matches.hits;
    const auto& part = provider_.version->parts.front();
    const auto name = lowerCase(part.name);
    double fps = 0;
    for (const auto& track : part.tracks)
      if (track.type == MovieTvTrack::Type::Video && track.fps > 0) fps = track.fps;
    // Keep the index into the issuing list private, even after ranking.
    std::vector<std::tuple<bool, bool, bool>> scores(hits.size());
    for (size_t i = 0; i < hits.size(); ++i) {
      const auto& hit = hits[i];
      if (hit.reference.empty() || hit.name.empty() || !label(hit.name, 512) ||
          !label(hit.language, 32) || !label(hit.codec, 32)) continue;
      scores[i] = {hit.hashMatch, name.find(lowerCase(hit.name)) != name.npos,
                   fps > 0 && std::abs(fps - hit.fps) < .01};
      s.order.push_back(i);
    }
    std::stable_sort(s.order.begin(), s.order.end(), [&](size_t a, size_t b) { return scores[a] > scores[b]; });
    for (size_t i : s.order) {
      const auto& hit = hits[i];
      // Put track tags before a long release name so variants stay distinct.
      std::ostringstream title;
      if (hit.forced) title << "FN · ";
      if (hit.hearingImpaired) title << "SDH · ";
      if (hit.fps > 0 && hit.fps <= 240) title << hit.fps << " fps · ";
      title << hit.name;
      if (!hit.language.empty()) title << " (" << hit.language << ")";
      v.rows.push_back({std::to_string(++s.nextId), title.str(), hit.language, hit.codec, {}});
    }
    v.phase = Phase::Results;
    if (v.rows.empty()) v.direct = provider_.subtitles->direct;
  } else if (auto* file = std::get_if<SubtitleFile>(&reply); file && localFile(*file)) {
    file->searchId = v.pending;
    file->selected = false;
    s.trial = std::move(*file);
    v.phase = Phase::Applying;
  } else {
    const auto* error = std::get_if<Error>(&reply);
    v.error = error ? *error : Error::Failed;
    if (v.error == Error::Expired) {
      s.matches = {};
      s.order.clear();
      v.rows.clear();
    }
    v.phase = Phase::Failed;
    v.pending.clear();
    if (v.source == Source::Server) v.direct = provider_.subtitles->direct;
  }
  searchUpdate();
}

// The trial is opened by loadfile, but unselected. The previous selection
// remains available if mpv cannot decode it or the viewer cancels.
bool StreamSwitch::prepareSearch(PreparedStream& next) {
  auto& s = *search_;
  if (next.request.part != active_.request.part || next.request.version != active_.request.version) return false;
  if (!s.retained && !s.trial) return true;
  if (burned(next)) return !attaching();
  if (!next.load.tracks) next.load.tracks.emplace();
  auto& files = next.load.tracks->external;
  files.erase(std::remove_if(files.begin(), files.end(), [](const SubtitleFile& f) {
    return !f.searchId.empty();
  }), files.end());
  if (s.retained) {
    files.push_back(*s.retained);
    files.back().selected = s.view.selected && pending_->edits.subtitle == Caption::None &&
                            !next.request.selection.subtitle;
  }
  if (attaching() && s.trial && (!s.retained || s.trial->searchId != s.retained->searchId))
    files.push_back(*s.trial);
  return true;
}

void StreamSwitch::pollSearch(VideoPlayer& player, bool scrubbing) {
  auto& s = *search_;
  if (s.job) {
    Search::Reply reply;
    if (s.job->take(reply)) {
      s.job.reset();
      searchResult(std::move(reply));
    }
  }
  if ((!s.trial && !s.verify) || pending_ || stage_ != Stage::Playing || player.loading() || player.failed() ||
      player.asleep() || scrubbing || player.seeking() || player.selectingTrack()) return;
  auto& v = s.view;
  const auto& file = s.verify ? *s.retained : *s.trial;
  using Pick = VideoPlayer::SubtitlePick;
  const bool attach = !s.verify && v.native == Native::ViewerSelection && !burned(active_);
  const auto result = player.pickSubtitle(file, attach);
  if (result == Pick::Waiting) return;
  if (s.verify) {
    s.verify = false;
    if (result != Pick::Selected) {
      player.clearSubtitle();
      v.selected = false;
      if (!s.job && !s.trial) return searchResult(Error::Failed);
      searchUpdate();
    }
    return;
  }
  if (result == Pick::Missing) {
    auto intent = active_.request;
    intent.reason = StreamRequest::Reason::Change;
    if (burned(active_)) intent.chooseSubtitle({});
    pending_ = Pending{std::move(intent), save_, Pending::For::Subtitle, TrackChange::SubtitleOnly};
    if (!active_.load.refreshOnWake) {
      // A Direct Play reader can be reopened under its existing lease.
      auto next = active_;
      if (const auto* current = player.currentTracks()) next.load.tracks = *current;
      if (!prepareSearch(next)) {
        discardTrial(player, false);
        return searchResult(Error::Failed);
      }
      pending_->target = next.request.part;
      pending_->work = std::move(next);
    }
    publish();
    return;
  }
  if (result != Pick::Selected) {
    discardTrial(player, true);
    return searchResult(Error::Failed);
  }
  active_.request.chooseSubtitle({});
  // HLS may have listed a previous, unselected result without loading it.
  if (active_.request.viewerPick) removeOnDemandRow(active_.choices, *provider_.version);
  accepted_.subtitle.reset();
  confirmed_.subtitle.reset();
  forgetSubtitle_ = true;
  s.displacedBurn.reset();
  for (const auto& row : v.rows)
    if (row.id == v.pending) v.retained = row;
  s.retained = std::move(s.trial);
  s.trial.reset();
  v.selected = true;
  v.pending.clear();
  v.phase = s.matches.hits ? Phase::Results : Phase::Idle;
  searchUpdate();
}
