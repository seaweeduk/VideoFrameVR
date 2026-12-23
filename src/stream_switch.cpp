// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_switch.h"

#include "library.h"
#include "movietv_servers.h"
#include "remote.h"
#include "stream_stops.h"
#include "video_player.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace {
using Reason = StreamRequest::Reason;
using Failure = MovieTvError::Reason;
using Type = MovieTvTrack::Type;

Reason reason(VideoPlayer::Refresh::Reason why) {
  using From = VideoPlayer::Refresh::Reason;
  switch (why) {
    case From::Wake: return Reason::Wake;
    case From::AfterUnload: case From::AfterFree: return Reason::Rescue;
    case From::MissedSeek: return Reason::MissedSeek;
    case From::Part: return Reason::Part;
  }
  return Reason::Wake;
}

bool has(const std::vector<StreamTrack>& tracks, const std::string& id) {
  return std::any_of(tracks.begin(), tracks.end(), [&](const auto& track) { return track.id == id; });
}

bool same(const StreamSelection& a, const StreamSelection& b) {
  return a.audio == b.audio && a.subtitle == b.subtitle && a.quality == b.quality;
}

// Replacing the inventory alone shouldn't close an open subtitle search.
// A reused id with a different original (even behind the same label) must.
bool sameTracks(const PreparedStream& old, const PreparedStream& next, Type type) {
  const auto& a = type == Type::Audio ? old.choices.audio : old.choices.subtitles;
  const auto& b = type == Type::Audio ? next.choices.audio : next.choices.subtitles;
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const auto& x, const auto& y) {
    if (x.id != y.id || x.index != y.index || x.name != y.name || x.language != y.language || x.codec != y.codec)
      return false;
    if (old.request.sources == next.request.sources) return true;
    auto left = streamTrackChoice(old.request, type, x.id);
    auto right = streamTrackChoice(next.request, type, y.id);
    const auto identity = [](const TrackChoice& t) {
      return std::tie(t.source, t.title, t.lang, t.codec, t.channels, t.forced, t.commentary,
                      t.hearingImpaired, t.visualImpaired);
    };
    return left && right && identity(*left) == identity(*right);
  });
}

// Keep the browser locator with the selected file across same-watch reloads.
void bindLocator(PreparedStream& input) {
  const auto& sub = input.request.restored.subtitle;
  if (!sub || sub->file.empty() || !input.load.tracks) return;
  const auto url = remote::mpvUrl(sub->file, true);
  for (auto& file : input.load.tracks->external)
    if (file.streamId.empty() && file.searchId.empty() && file.url == url) file.locator = sub->file;
}
}  // namespace

StreamSwitch::StreamSwitch(const StreamOpen& opening)
    : provider_(opening.provider), active_(opening.initial), accepted_(active_.request.selection) {
  bindLocator(active_);
  if (provider_.subtitles) initSearch();
  publish(true);
}

void StreamSwitch::publish(bool newChoices) {
  static uint64_t generation = 0;  // only the frame thread publishes
  auto shown = std::make_shared<StreamView>();
  shown->generation = newChoices ? ++generation : view_->generation;
  shown->choices = active_.choices;
  if (search_) shown->search = std::make_shared<const StreamView::Search>(search_->view);
  shown->selected = accepted_;
  if (pending_) shown->pending = pending_->intent.selection;
  else if (stage_ == Stage::Loading) shown->pending = active_.request.selection;
  if (stage_ == Stage::Playing || stage_ == Stage::Ended) shown->playing = active_.output;
  view_ = std::move(shown);
}

void StreamSwitch::cancel() {
  if (!pending_) return;
  pending_.reset();  // cancels a worker, or drops its ready input
  publish();
}

void StreamSwitch::change(const StreamChange& change, MovieTvServers& servers, VideoPlayer& player) {
  if (change.generation != view_->generation || !connected()) return;
  if (const auto* search = std::get_if<StreamChange::Search>(&change.value)) return searchChange(*search, player);
  // Let the manual change land first. The staged bytes can follow it.
  const bool combine = pending_ && !adapting() && !attaching();
  auto intent = combine ? pending_->intent : active_.request;
  auto tracks = combine ? pending_->tracks : TrackChange::None;
  auto save = pending_ ? pending_->save : save_;
  auto edits = combine ? pending_->edits : Edits{};
  const auto& choices = active_.choices;
  const auto* quality = std::get_if<StreamQuality>(&change.value);
  if (quality) {
    const auto& list = choices.qualities;
    if (std::find(list.begin(), list.end(), *quality) == list.end()) return;
    bitrate_ = {};
    intent.adaptive = StreamQuality::Automatic;
    intent.selection.quality = *quality;
    save = servers.preferences(provider_.server);
    if (save) intent.capKbps = save->capKbps;
  } else if (const auto* audio = std::get_if<StreamChange::Audio>(&change.value)) {
    if (!has(choices.audio, audio->id)) return;
    player.cancelTrack(true);
    loadingEdits_.audio = false;
    edits.audio = true;
    intent.chooseAudio(audio->id);
    tracks = TrackChange::Audio;
  } else {
    const auto& subtitle = std::get<StreamChange::Subtitle>(change.value).id;
    if (subtitle && !has(choices.subtitles, *subtitle)) return;
    if (search_) discardTrial(player, false);
    player.cancelTrack(false);
    loadingEdits_.subtitle = Caption::None;
    edits.subtitle = Caption::Choice;
    intent.chooseSubtitle(subtitle);
    if (tracks != TrackChange::Audio) tracks = TrackChange::SubtitleOnly;
  }
  // Even a press on the already selected Automatic cancels a probe.
  if (adapting() || attaching()) cancel();
  if (pending_ && (tracks == TrackChange::SubtitleOnly) == (pending_->tracks == TrackChange::SubtitleOnly) &&
      same(intent.selection, pending_->intent.selection) &&
      intent.audioChosen == pending_->intent.audioChosen && intent.subtitleChosen == pending_->intent.subtitleChosen &&
      intent.capKbps == pending_->intent.capKbps && edits.subtitle == pending_->edits.subtitle &&
      edits.audio == pending_->edits.audio) {
    pending_->tracks = tracks;
    pending_->save = std::move(save);
    return;
  }
  if (same(intent.selection, active_.request.selection) && stage_ != Stage::Failed &&
      (!quality || *quality != StreamQuality::Automatic || intent.capKbps == active_.request.capKbps)) {
    // Its first picture may have arrived while a different choice was pending.
    if (quality && pending_ && !intent.originalOnly && save && save->quality != *quality) {
      if (stage_ == Stage::Playing) servers.set({provider_.server, *quality});
      else if (stage_ == Stage::Loading) save_ = std::move(save);
    }
    if (edits.subtitle == Caption::Choice && !intent.selection.subtitle) {
      player.selectSubtitle(0);
      edits.subtitle = Caption::None;  // wait for the local Off reply
    }
    cancel();
    if (stage_ == Stage::Loading) loadingEdits_.merge(edits);
    else if (!player.failed()) confirmInput(player, edits);
    return;
  }
  intent.reason = Reason::Change;
  pending_ = Pending{std::move(intent), std::move(save), Pending::For::Choice, tracks};
  pending_->edits = edits;
  publish();
}

// The native command is only an intention until its tagged reply. Keep a
// pending quality switch but don't let it replace the input under the pick.
void StreamSwitch::localTrack(VideoPlayer& player, bool audio) {
  if (adapting() || attaching()) cancel();
  if (audio) loadingEdits_.audio = false;
  else {
    loadingEdits_.subtitle = Caption::None;
    if (search_) discardTrial(player, false);
    // Browsing a file supersedes an outstanding server subtitle pick,
    // even if mpv ultimately refuses the file. Keep a coalesced sound.
    if (pending_ && pending_->edits.subtitle != Caption::None) {
      auto& p = *pending_;
      p.intent.selection.subtitle = active_.request.selection.subtitle;
      p.intent.subtitleChosen = active_.request.subtitleChosen;
      p.intent.restored.subtitle = active_.request.restored.subtitle;
      p.edits.subtitle = Caption::None;
      p.work.emplace<std::monostate>();
      if (p.tracks == TrackChange::SubtitleOnly && !p.save && !p.token &&
          same(p.intent.selection, active_.request.selection)) cancel();
      else publish();
    }
  }
}

// Converted sound, burned subtitles and Off are part of the landed
// picture. For actual player tracks require the selected inventory too.
void StreamSwitch::confirmInput(VideoPlayer& player, Edits edits) {
  auto& request = active_.request;
  const auto& selected = request.selection;
  if (edits.audio && selected.audio) {
    if (!active_.load.refreshOnWake) player.verifyTrack(true);
    else {
      confirmed_.audio = streamTrackChoice(request, Type::Audio, *selected.audio);
      if (confirmed_.audio) request.chooseAudio(*selected.audio);
    }
  }
  if (edits.subtitle == Caption::None) return;
  if (edits.subtitle == Caption::File) return player.verifyTrack(false);
  if (!selected.subtitle) {
    confirmed_.subtitle.emplace().source = TrackChoice::Source::Off;
    return;
  }
  if (!burned(active_)) return player.verifyTrack(false);
  confirmed_.subtitle = streamTrackChoice(request, Type::Subtitle, *selected.subtitle);
  if (confirmed_.subtitle) request.chooseSubtitle(selected.subtitle);
}

void StreamSwitch::confirmLocal(const InitialTracks& tracks, bool audio, TrackChoice choice) {
  const auto index = audio ? tracks.audioIndex : tracks.subtitleIndex;
  const auto& list = audio ? active_.choices.audio : active_.choices.subtitles;
  std::optional<std::string> id;
  if (index) {
    if (active_.load.refreshOnWake) return;  // output index, not the original
    for (const auto& track : list) {
      if (track.index != index) continue;
      if (id) return;
      id = track.id;
    }
    if (!id) return;
  } else if (audio) {
    return;
  } else if (choice.source != TrackChoice::Source::Off) {
    for (const auto& sub : tracks.external) {
      if (!sub.selected || sub.streamId.empty()) continue;
      if (id || !has(list, sub.streamId)) return;
      id = sub.streamId;
    }
    if (!id && choice.file.empty()) return;
    if (id && active_.load.refreshOnWake && id != active_.request.selection.subtitle) return;
  }
  if (id) {
    auto original = streamTrackChoice(active_.request, audio ? Type::Audio : Type::Subtitle, *id);
    if (!original) return;
    choice = std::move(*original);
  }
  if (!audio && search_ && search_->view.selected) {
    search_->view.selected = search_->verify = false;
    ++search_->view.revision;
  }
  // A local file cannot turn off a burn. Verify it again on the clean input.
  const bool replace = !id && burned(active_);
  const auto caption = choice.file.empty() ? Caption::Choice : Caption::File;
  const auto pick = [&](StreamRequest& r) {
    if (audio) r.chooseAudio(*id);
    else r.chooseSubtitle(id);
  };
  if (replace) {
    if (!pending_) pending_ = Pending{active_.request, save_};
  } else {
    pick(active_.request);
    (audio ? accepted_.audio : accepted_.subtitle) = id;
    (audio ? confirmed_.audio : confirmed_.subtitle) = std::move(choice);
  }
  if (pending_) {
    pick(pending_->intent);
    if (audio) pending_->tracks = TrackChange::Audio;
    else if (pending_->tracks != TrackChange::Audio) pending_->tracks = TrackChange::SubtitleOnly;
    if (audio) pending_->edits.audio = false;
    else pending_->edits.subtitle = replace ? caption : Caption::None;
    pending_->intent.reason = Reason::Change;
    pending_->work.emplace<std::monostate>();
  }
  publish();
}

void StreamSwitch::saveTrackChanges(VideoPlayer& player, Library& library, const std::string& location) {
  if (stage_ == Stage::Playing || stage_ == Stage::Ended) {
    if (auto changes = player.takeTrackChanges()) {
      if (const auto* tracks = player.currentTracks()) {
        if (changes->audio) confirmLocal(*tracks, true, std::move(*changes->audio));
        if (changes->subtitle) confirmLocal(*tracks, false, std::move(*changes->subtitle));
      }
    }
  }
  if (forgetSubtitle_) {
    if (!confirmed_.subtitle) library.forgetSubtitle(location);
    forgetSubtitle_ = false;
  }
  if (!confirmed_.empty()) {
    library.rememberTracks(location, confirmed_);
    confirmed_ = {};
  }
}

void StreamSwitch::originalOnly(const VideoPlayer& player) {
  if (active_.request.originalOnly || player.playback().views == TwoViews::No ||
      player.path() != active_.load.source.path) return;
  active_.request.originalOnly = true;
  active_.request.selection.quality = StreamQuality::Original;
  accepted_.quality = StreamQuality::Original;
  active_.choices.qualities = {StreamQuality::Original};
  save_.reset();
  pending_.reset();
  publish(true);
}

void StreamSwitch::failure(VideoPlayer& player) {
  if (!player.failed() || stage_ == Stage::Failed || player.failure() == PlaybackFailure::CloseTimedOut) return;
  if (search_) {
    search_->verify = false;
    discardTrial(player, true);
  }
  originalOnly(player);
  if (adapting()) cancel();
  stage_ = Stage::Failed;
  loadingEdits_ = {};
  if (active_.load.refreshOnWake) active_.lease.reset();
  if (!pending_ && !player.streamRefresh() && !player.decoderRefused() && !player.gpuMemoryFailed() &&
      player.failure() != PlaybackFailure::Refused && active_.request.reason != Reason::MissedSeek && connected()) {
    auto retry = active_.request;
    if (streamFallback(retry, active_.output.mode)) {
      active_.request.fallbackFrom = retry.fallbackFrom;
      pending_ = Pending{std::move(retry), save_, Pending::For::Choice, loadingTracks_};
    }
  }
  publish();
}

void StreamSwitch::ended(VideoPlayer& player) {
  if (stage_ == Stage::Ended) return;
  if (search_) discardTrial(player, false);
  stage_ = Stage::Ended;
  if (active_.load.refreshOnWake) active_.lease.reset();
  pending_.reset();
  publish();
}

void StreamSwitch::picture(VideoPlayer& player, MovieTvServers& servers) {
  originalOnly(player);
  if (active_.load.refreshOnWake && !active_.received && active_.request.selection.quality == StreamQuality::Automatic)
    player.watchDownload();
  const auto size = player.decodedSize();
  if (size.width > 0 && size.height > 0) {
    active_.output.width = size.width;
    active_.output.height = size.height;
  }
  stage_ = Stage::Playing;
  loadingTracks_ = TrackChange::None;
  confirmInput(player, std::exchange(loadingEdits_, Edits{}));
  if (search_) search_->verify = search_->view.selected;
  accepted_ = active_.request.selection;
  if (save_ && !pending_ && connected() && save_ == servers.preferences(provider_.server))
    servers.set({provider_.server, active_.request.selection.quality});
  save_.reset();
  publish();
  active_.request.reason = Reason::Change;
}

// A joined encode can cross a boundary without a player reload. Rebind
// the strip, including a pending intent, to that part's original ids.
void StreamSwitch::joinedPart(const VideoPlayer& player) {
  const auto& v = *provider_.version;
  if (active_.load.part || v.parts.size() == 1 || !player.positionKnown() || player.seeking()) return;
  const double position = player.playback().position;
  const auto& part = v.parts[streamPart(v, position)];
  if (active_.request.part == part.id) return;
  auto next = active_.request;
  next.position = position;
  if (!streamTarget(next, v)) return;
  next.adaptive = active_.request.adaptive;  // the same joined encode keeps playing
  if (adapting()) pending_.reset();
  active_.request = std::move(next);
  bitrate_ = {};
  accepted_ = active_.request.selection;
  active_.choices = streamChoices(part, std::move(active_.choices.qualities));
  if (pending_) {
    pending_->intent.position = position;
    if (!streamTarget(pending_->intent, v)) pending_.reset();
  }
  publish(true);
}

StreamSwitch::Update StreamSwitch::reject(VideoPlayer& player, MovieTvError error, double now) {
  if (attaching()) {
    discardTrial(player, false);
    searchResult(SubtitleSearch::Error::Failed);
    return {};
  }
  if (adapting()) {
    const bool later = error.reason == Failure::Unreachable;
    if (later) bitrate_.unreachable(now);
    else bitrate_.refused(active_.request, pending_->intent);
    cancel();
    if (later) return {};  // the current input still plays, and nobody asked for another
    return error;
  }
  auto& intent = pending_->intent;
  if (connected() && streamFallback(intent, error.reason)) {
    active_.request.fallbackFrom = intent.fallbackFrom;
    pending_->work.emplace<std::monostate>();
    return {};
  }
  if (pending_->token) {
    const auto failure = error.reason == Failure::Unreachable ? PlaybackFailure::Unreachable : PlaybackFailure::Error;
    player.failRefresh(*pending_->token, failure);
    stage_ = Stage::Failed;
    loadingEdits_ = {};
    if (active_.load.refreshOnWake) active_.lease.reset();
  }
  cancel();
  return error;
}

StreamSwitch::Update StreamSwitch::adopt(VideoPlayer& player, PreparedStream& next) {
  if (!connected()) {
    cancel();
    return {};
  }
  // Refreshed detail may omit the chapters and markers of this watch.
  next.load.timeline = active_.load.timeline;
  switch (player.replaceStream(next.load, pending_->token)) {
    case VideoPlayer::Replace::Wait: return {};
    case VideoPlayer::Replace::Stale:
      pending_->work.emplace<std::monostate>();
      return {};
    case VideoPlayer::Replace::Started: break;
  }
  if (search_) {
    if (attaching() && burned(active_) && !next.request.selection.subtitle)
      search_->displacedBurn = active_.request;
    if (search_->view.selected && (pending_->edits.subtitle != Caption::None || next.request.selection.subtitle)) {
      search_->view.selected = search_->verify = false;
      ++search_->view.revision;
    }
  }
  const bool changed = active_.request.part != next.request.part || active_.choices.qualities != next.choices.qualities ||
                       !sameTracks(active_, next, Type::Audio) || !sameTracks(active_, next, Type::Subtitle);
  save_ = next.request.originalOnly ? nullptr : pending_->save;
  if (changed) accepted_ = next.request.selection;
  if (next.request.part != active_.request.part) bitrate_ = {};
  active_ = std::move(next);  // release the previous input only once the new load has started
  if (active_.request.sources) provider_.version = active_.request.sources;
  // A new pick can coalesce only until the input is adopted.
  loadingTracks_ = pending_->tracks == TrackChange::SubtitleOnly ? TrackChange::SubtitleOnly : TrackChange::None;
  loadingEdits_.merge(pending_->edits);
  pending_.reset();
  stage_ = Stage::Loading;
  publish(changed);
  return Started{};
}

void StreamSwitch::adapt(const VideoPlayer& player, const MovieTvServers& servers, double now, bool scrubbing) {
  const auto& request = active_.request;
  const auto& play = player.playback();
  if (request.originalOnly || request.selection.quality != StreamQuality::Automatic) return;
  if (stage_ != Stage::Playing || player.loading() || player.failed() || player.asleep() ||
      play.endReached || play.paused || scrubbing || player.seeking() || !player.positionKnown()) {
    bitrate_.interrupt();
    if (adapting()) cancel();
    return;
  }
  if (pending_ || (search_ && (search_->trial || search_->verify)) || !bitrate_.due(now)) return;
  const auto prefs = servers.preferences(provider_.server);
  StreamQuality ceiling;
  if (!prefs || request.capKbps == prefs->capKbps) {
    // When read-ahead finishes there can still be a valid final speed
    // sample for recovery, but the full cache never calls for a drop.
    const double buffered = std::max(0., play.bufferedUntil - play.position);
    auto target = bitrate_.sample(active_, now, player.downloadKbps(), buffered, player.waiting(), play.readAhead);
    if (!target || (play.duration > 0 && play.duration - play.position < 5)) return;
    ceiling = *target;
  }
  auto next = request;
  if (prefs) next.capKbps = prefs->capKbps;
  next.adaptive = ceiling;
  next.reason = Reason::Change;
  pending_ = Pending{std::move(next), {}, Pending::For::Adaptive};
  bitrate_.interrupt();
  publish();
}

StreamSwitch::Update StreamSwitch::poll(VideoPlayer& player, const MovieTvServers& servers, double now,
                                        bool scrubbing) {
  originalOnly(player);
  joinedPart(player);
  if (search_ && (search_->job || search_->trial || search_->verify)) pollSearch(player, scrubbing);
  adapt(player, servers, now, scrubbing);
  const auto demand = player.streamRefresh();
  if (demand && attaching()) cancel();  // refresh has its own token and recovery rules
  if (stage_ == Stage::Ended && !player.playback().endReached && !demand && !pending_) {
    // Seeking back from the final frame: the previous encode has stopped.
    if (active_.load.refreshOnWake) {
      pending_ = Pending{active_.request, {}};
      pending_->intent.reason = Reason::Change;
      publish();
    } else {
      stage_ = Stage::Playing;
    }
  }
  if (!pending_ && demand) {
    pending_ = Pending{active_.request, save_, Pending::For::Refresh, loadingTracks_};
    pending_->intent.reason = reason(demand->reason);
    publish();
  }
  if (!pending_) return {};
  if (!demand && !player.failed() && player.selectingTrack()) return {};
  auto& p = *pending_;
  const auto why = p.intent.reason;
  if (!demand && p.why == Pending::For::Refresh) {
    cancel();  // a newer seek came back into the current part
    return {};
  }
  const auto token = demand ? std::optional<uint64_t>(demand->token) : std::nullopt;
  const double position = player.restartPosition();
  const auto& v = *provider_.version;
  const auto& part = v.parts[streamPart(v, position)];
  if (token != p.token || part.id != p.target) {
    p.work.emplace<std::monostate>();
    p.token = token;
    p.target = part.id;
  }
  if (std::holds_alternative<std::monostate>(p.work)) {
    // Keep only the latest intent while the previous worker unwinds and
    // its encoder stops. Original never needs a free encoder.
    if (!resolving_.expired()) return {};
    if (p.intent.selection.quality != StreamQuality::Original && StreamStops::retiring()) return {};
    auto request = p.intent;
    if (demand && why != Reason::Fallback) request.reason = reason(demand->reason);
    request.position = position;
    if (!streamTarget(request, v)) return reject(player, {Failure::TrackUnavailable}, now);
    // Match the chosen audio across parts first. On a subtitle-only
    // switch Plex must refuse a mismatch, not write the old selection.
    request.protectAudio = p.tracks == TrackChange::SubtitleOnly;
    auto ticket = std::make_shared<Resolution::Ticket>();
    resolving_ = ticket;
    p.work = std::make_unique<Job>([resolve = provider_.resolve, request = std::move(request), ticket](const auto& cancel) {
      return Resolution{ticket, resolve(request, cancel)};
    });
    return {};
  }
  if (auto* job = std::get_if<std::unique_ptr<Job>>(&p.work)) {
    Resolution reply;
    if (!(*job)->take(reply)) return {};
    if (adapting()) {
      const auto prefs = servers.preferences(provider_.server);
      if (prefs && prefs->capKbps != p.intent.capKbps) {
        cancel();
        return {};
      }
    }
    if (auto* error = std::get_if<MovieTvError>(&reply.result)) return reject(player, *error, now);
    auto& next = std::get<PreparedStream>(reply.result);
    bindLocator(next);
    // Burned subtitles and explicit Off have no selected player track.
    // Override the player's normal preservation of a selected user file
    // by URL, only in this replacement (the current input still plays).
    const auto* tracks = player.currentTracks();
    if (tracks && (p.edits.subtitle == Caption::Choice || next.request.selection.subtitle)) {
      if (!next.load.tracks) next.load.tracks.emplace();
      for (const auto& sub : tracks->external) {
        if (!sub.streamId.empty() || !sub.searchId.empty() || !sub.selected) continue;
        next.load.tracks->external.push_back(sub);
        next.load.tracks->external.back().selected = false;
      }
    }
    if (search_ && !prepareSearch(next)) return reject(player, {Failure::TrackUnavailable}, now);
    p.work = std::move(next);
  }
  return adopt(player, std::get<PreparedStream>(p.work));
}
