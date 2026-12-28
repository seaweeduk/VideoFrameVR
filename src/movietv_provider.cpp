// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_access.h"

#include "location.h"
#include "movietv_subtitles.h"
#include "opensubtitles.h"
#include "remote.h"
#include "stream_policy.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace {
using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;
using Type = MovieTvTrack::Type;

uint64_t numericId(std::string_view text) {
  if (text.empty()) return 0;
  uint64_t id = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, id);
  return parsed.ec == std::errc{} && parsed.ptr == end ? id : 0;
}

std::pair<uint64_t, uint64_t> subtitleIds(const MovieTvTitle& title) {
  std::string_view id = title.imdb;
  if (id.substr(0, 2) == "tt") id.remove_prefix(2);
  const auto imdb = numericId(id);
  return {imdb, imdb ? 0 : numericId(title.tmdb)};
}

// A language code, not free text. Clients map supported codes to their
// own spelling (including regional variants).
bool subtitleLanguage(std::string_view code) {
  const auto split = code.find('-');
  const auto language = code.substr(0, split);
  const auto letters = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (language.size() < 2 || language.size() > 3 || !std::all_of(language.begin(), language.end(), letters))
    return false;
  if (split == code.npos) return true;
  const auto region = code.substr(split + 1);
  return (region.size() == 2 || region.size() == 4) && std::all_of(region.begin(), region.end(), letters);
}

// Item-level results don't establish a clock for an individual reel.
// Never substitute a sibling's public ids, or a title from a private library.
template <typename Find>
std::shared_ptr<const SubtitleSearch> bindSubtitles(const MovieTvAbilities& abilities, const MovieTvTitle& title,
                                                   const MovieTvPlay& play, const MovieTvVersion& version,
                                                   Find find, DirectSubtitles direct = {}) {
  using Item = MovieTvItem::Type;
  // A viewer-level pick addresses the title, not a particular cut.
  if (abilities.subtitles == MovieTvAbilities::Subtitles::ViewerSelection && title.versions.size() != 1)
    return {};
  const auto* item = title.playItem(version);
  if (!item || item->id != play.item || (item->type != Item::Movie && item->type != Item::Episode) ||
      version.parts.size() != 1) return {};
  uint64_t imdb = 0, tmdb = 0;
  const auto& file = version.parts.front();
  const bool sibling = title.item.id != item->id;
  const bool enabled = direct.find && direct.fetch;
  if (enabled && !sibling) std::tie(imdb, tmdb) = subtitleIds(title);
  const bool offerDirect = imdb || tmdb || (enabled && sibling && file.id == play.item &&
                                            file.sourceId == play.version && version.id == play.version);
  if (abilities.subtitles == MovieTvAbilities::Subtitles::None && !offerDirect) return {};
  auto search = std::make_shared<SubtitleSearch>();
  search->native = abilities.subtitles;
  search->direct = offerDirect;
  search->directFallbackOnly = abilities.directFallbackOnly;
  search->find = [find = std::move(find), part = file.id, native = search->native, offerDirect,
                  direct, imdb, tmdb](SubtitleSearch::Source source, const std::string& target,
                                      const std::string& language, Cancel cancel)
      -> SubtitleSearch::Result<SubtitleSearch::Matches> {
    if (cancel || part != target || !subtitleLanguage(language)) return SubtitleSearch::Error::Unavailable;
    if (source == SubtitleSearch::Source::Server) {
      if (native == MovieTvAbilities::Subtitles::None) return SubtitleSearch::Error::Unavailable;
      return find(language, cancel, DirectSubtitles{}, 0, 0);
    }
    if (source != SubtitleSearch::Source::Direct || !offerDirect) return SubtitleSearch::Error::Unavailable;
    return find(language, cancel, direct, imdb, tmdb);
  };
  return search;
}

// Detail describes the title. A longer or shorter cut may put the same
// scene at a different time. Never stretch the markers to fit it.
std::shared_ptr<const TitleTimeline> timelineFor(TitleTimeline timeline, double itemDuration,
                                                 double duration, bool segments) {
  if (!(duration > 0) || !std::isfinite(duration) ||
      (itemDuration > 0 && std::abs(itemDuration - duration) > 1)) return {};

  auto& chapters = timeline.chapters;
  chapters.erase(std::remove_if(chapters.begin(), chapters.end(), [duration](const Chapter& c) {
    return !(c.time >= 0 && c.time < duration);
  }), chapters.end());
  std::stable_sort(chapters.begin(), chapters.end(), [](const Chapter& a, const Chapter& b) {
    return a.time < b.time;
  });
  chapters.erase(std::unique(chapters.begin(), chapters.end(), [](const Chapter& a, const Chapter& b) {
    return a.time == b.time;
  }), chapters.end());
  if (chapters.size() == 1 && chapters.front().time == 0) chapters.clear();

  auto& marks = timeline.segments;
  if (!segments) marks.clear();
  marks.erase(std::remove_if(marks.begin(), marks.end(), [duration](const TitleSegment& s) {
    return !(s.begin >= 0 && s.begin < s.end && s.end <= duration);
  }), marks.end());
  const auto key = [](const TitleSegment& s) { return std::tie(s.begin, s.end, s.kind); };
  std::sort(marks.begin(), marks.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
  marks.erase(std::unique(marks.begin(), marks.end(), [&](const auto& a, const auto& b) {
    return key(a) == key(b);
  }), marks.end());
  // Drop a whole group of conflicting intervals. Touching intervals
  // and distinct credits either side of a scene are independent.
  size_t kept = 0;
  for (size_t i = 0; i < marks.size();) {
    double end = marks[i].end;
    size_t next = i + 1;
    while (next < marks.size() && marks[next].begin < end) end = std::max(end, marks[next++].end);
    if (next == i + 1) marks[kept++] = marks[i];
    i = next;
  }
  marks.resize(kept);
  if (chapters.empty() && marks.empty()) return {};
  return std::make_shared<const TitleTimeline>(std::move(timeline));
}

// The saved name can outlive the file. Open on the resolver worker and
// keep the same file through the player's asynchronous load and retries.
std::optional<SubtitleFile> localCaption(const Offline::Download& copy, const MovieTvTrack& t, bool selected) {
  const auto path = copy.movie->captionPath(copy.root, t.id);
  if (path.empty()) return {};
  struct Caption {
    int fd = -1;
    ~Caption() { if (fd >= 0) ::close(fd); }
  };
  auto file = std::make_shared<Caption>();
  file->fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  struct stat st;
  char first;
  if (file->fd < 0 || ::fstat(file->fd, &st) || !S_ISREG(st.st_mode) || ::pread(file->fd, &first, 1, 0) != 1)
    return {};
  return SubtitleFile{"/proc/self/fd/" + std::to_string(file->fd), t.name, t.language, selected, file, t.id};
}

// Check a browsed subtitle on the opening worker, before it can suppress
// the server's default or a burn. A missing file doesn't erase the choice.
bool availableCaption(const std::string& path) {
  if (remote::isRemote(path)) {
    remote::Entry entry;
    return remote::stat(path, entry) == remote::Status::Ok && !entry.folder && entry.size;
  }
  struct stat st;
  return !::stat(path.c_str(), &st) && S_ISREG(st.st_mode) && st.st_size > 0 && !::access(path.c_str(), R_OK);
}

bool initialTarget(StreamRequest& first, const MovieTvAccount& account, const VideoKey& key,
                   std::shared_ptr<const MovieTvVersion> version) {
  first.sources = std::move(version);
  first.restored = account.tracks.get(key);
  const auto& sub = first.restored.subtitle;
  if (sub && !sub->file.empty() && !availableCaption(sub->file)) first.restored.subtitle.reset();
  return streamTarget(first, *first.sources);
}

// Direct Play uses file indices. HLS already contains the selected
// sound and any burn. Spend the shared budget on selected captions first.
std::optional<InitialTracks> tracksFor(const MovieTvPart& part, StreamRequest& request,
                                       MovieTvFile file, bool direct, Cancel cancel,
                                       const Offline::Download* copy = nullptr) {
  InitialTracks tracks;
  MovieTvSubtitle::Budget budget;
  const auto attach = [&](const MovieTvTrack& t, bool selected) {
    if (cancel || !budget.attempts) return false;
    if (copy) {
      auto sub = localCaption(*copy, t, selected);
      if (!sub) return false;
      tracks.external.push_back(std::move(*sub));
    } else {
      if (t.reference.empty()) return false;
      file.path = t.reference;
      auto sub = MovieTvSubtitle::open(file, t.codec, cancel, budget);
      if (!sub) return false;
      tracks.external.push_back({sub->path(), t.name, t.language, selected, std::move(sub), t.id});
    }
    return true;
  };
  auto& selection = request.selection;
  const auto select = [&](Type type, const std::optional<std::string>& id, bool fallback) {
    if (!id) return true;
    for (const auto& t : part.tracks) {
      if (t.type != type || t.id != id) continue;
      if (type == Type::Subtitle && (t.external || (!direct && !t.reference.empty())))
        return attach(t, true);
      if (!direct) return !fallback;  // an already negotiated stream can't acquire another burn
      if (!t.index) return false;
      (type == Type::Audio ? tracks.audioIndex : tracks.subtitleIndex) = t.index;
      return true;
    }
    return false;
  };
  if (!select(Type::Audio, selection.audio, false)) {
    if (request.protectAudio || !request.audioChosen || !request.restored.audio) return {};
    request.audioChosen = false;
    selection.audio = streamDefault(part, Type::Audio);
    if (!select(Type::Audio, selection.audio, true)) selection.audio.reset();
  }
  std::optional<std::string> failed;
  if (!select(Type::Subtitle, selection.subtitle, false)) {
    // A bad on-demand default must not prevent opening the video.
    // Explicit picks stay strict. The caller checks refusal and cancellation.
    const bool optional = !copy && !request.subtitleChosen &&
        std::any_of(part.tracks.begin(), part.tracks.end(), [&](const auto& t) {
          return t.onDemand && t.id == selection.subtitle;
        });
    if (!optional && (!request.subtitleChosen || !request.restored.subtitle)) return {};
    failed = std::move(selection.subtitle);
    request.subtitleChosen = false;
    selection.subtitle = streamDefault(part, Type::Subtitle);
    if (selection.subtitle == failed || !select(Type::Subtitle, selection.subtitle, true)) selection.subtitle.reset();
  }
  const auto& sub = request.restored.subtitle;
  if (sub && !sub->file.empty()) tracks.external.push_back({remote::mpvUrl(sub->file, true), {}, {}, true});
  if (direct) {
    for (const auto& t : part.tracks) {
      if (cancel || !budget.attempts) break;
      if (t.type == Type::Subtitle && t.external && t.id != failed && t.id != selection.subtitle &&
          !(failed && t.selected))
        attach(t, false);
    }
  }
  return tracks;
}

StreamOutput directOutput(const MovieTvVersion& version, const MovieTvPart& part) {
  // Use a version-wide size only when the server gives no per-file sizes.
  for (const auto& p : version.parts)
    if (p.width || p.height) return {StreamMode::DirectPlay, part.width, part.height};
  return {StreamMode::DirectPlay, version.width, version.height};
}

std::string displayTitle(const MovieTvItem& item, const MovieTvVersion& version) {
  if (item.title.empty()) return version.parts.front().name;
  return item.showTitle.empty() ? item.title : item.showTitle + " · " + item.title;
}

double resume(double position, double duration, const std::optional<MovieTvProgress>& saved) {
  if (!std::isfinite(position) || position < 0) position = 0;
  if (saved) {
    position = saved->baseline.positionMs / 1000.;
    if (saved->pending) position = saved->pending->finished ? 0 : saved->pending->positionMs / 1000.;
  }
  return duration > 0 ? std::min(position, duration) : position;
}

OpenRequest openRequest(std::string locator, VideoKey key, std::shared_ptr<StreamOpen> opening,
                        std::shared_ptr<MovieTvPlayback> playback, TitleTimeline timeline,
                        double itemDuration, bool segments) {
  auto& load = opening->initial.load;
  load.timeline = timelineFor(std::move(timeline), itemDuration, load.titleDuration, segments);
  static std::atomic<uint64_t> nextReport{0};
  OpenRequest request;
  request.path = std::move(locator);
  request.reportPath = "movietv:" + std::to_string(++nextReport);
  request.movie = std::move(playback);
  request.key = std::move(key);
  request.title = load.title;
  request.start = load.start;
  request.resume = false;
  request.stream = std::move(opening);
  return request;
}

MovieTvResult<PreparedStream> localInput(const Offline::Download& copy, const StreamRequest& request, Cancel cancel) {
  const auto& version = copy.movie->version;
  const auto& part = version.parts.front();
  const auto& item = copy.movie->item;
  if (request.part != part.id || request.version != version.id) return MovieTvError{Reason::InvalidReply};
  PreparedStream input;
  input.request = request;
  auto& load = input.load;
  load.title = displayTitle(item, version);
  load.titleDuration = *streamDuration(version, item.duration);
  load.source.path = copy.path;
  load.start = request.position;
  load.tracks = tracksFor(part, input.request, {}, true, cancel, &copy);
  input.request.protectAudio = false;
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (!load.tracks) return MovieTvError{Reason::TrackUnavailable};
  input.output = directOutput(version, part);
  input.choices = streamChoices(part, {StreamQuality::Original});
  // Offer only embedded tracks or captions we could actually open.
  auto& subtitles = input.choices.subtitles;
  const auto& files = load.tracks->external;
  subtitles.erase(std::remove_if(subtitles.begin(), subtitles.end(), [&](const StreamTrack& track) {
    return !track.index && std::none_of(files.begin(), files.end(), [&](const SubtitleFile& sub) {
      return sub.streamId == track.id;
    });
  }), subtitles.end());
  return input;
}

bool matchesCopy(const Offline::Download& copy, const MovieTvVersion& version) {
  if (version.parts.size() != 1 || copy.movie->version.parts.size() != 1) return false;
  const auto& local = copy.movie->version.parts.front();
  const auto& part = version.parts.front();
  return part.id == local.id && part.name == local.name && (!part.bytes || part.bytes == local.bytes);
}

const MovieTvItem* matchingCut(const MovieTvTitle& fresh, const MovieTvVersion& chosen) {
  const auto* version = fresh.version(chosen.id);
  if (!version) return nullptr;
  const auto sameFile = [](const MovieTvPart& x, const MovieTvPart& y) {
    return x.id == y.id && x.sourceId == y.sourceId && x.name == y.name && x.bytes == y.bytes;
  };
  const auto& parts = version->parts;
  if (!std::equal(chosen.parts.begin(), chosen.parts.end(), parts.begin(), parts.end(), sameFile)) return nullptr;
  const auto* item = fresh.playItem(*version);
  return item && item->id == fresh.item.id ? item : nullptr;
}
}  // namespace

MovieTvResult<OpenRequest> MovieTvAccess::local(const std::shared_ptr<MovieTvAccount>& account,
                                                const MovieTvPlay& play, Cancel cancel) {
  auto copy = account->movies.copy(play);
  if (!copy || play.version.empty()) return MovieTvError{Reason::NoVersions};
  // Use the saved bookmark now. The reporter checks it before going live.
  auto local = play;
  local.offlineOnly = true;
  const auto& saved = *copy->movie;
  auto about = std::make_shared<MovieTvAbout>();
  about->serverId = saved.server;
  about->service = saved.service;
  about->itemId = saved.item.id;
  about->versionId = saved.version.id;
  about->title.item = saved.item;
  about->title.versions.push_back(saved.version);
  return fromCopy(account, local, *copy, std::move(about), account->current(), cancel);
}

MovieTvResult<OpenRequest> MovieTvAccess::fromCopy(const std::shared_ptr<MovieTvAccount>& account,
                                                   const MovieTvPlay& play, const Offline::Download& copy,
                                                   std::shared_ptr<MovieTvAbout> about,
                                                   std::weak_ptr<MovieTvAccess> source, Cancel cancel) {
  const auto& saved = *copy.movie;
  const auto& version = saved.version;
  if (version.parts.size() != 1) return MovieTvError{Reason::MultipleParts};
  if (cancel || !account->movies.present(copy.id)) return MovieTvError{Reason::Unreachable};
  const auto& item = saved.item;
  const double duration = *streamDuration(version, item.duration);
  StreamRequest first;
  first.version = version.id;
  first.originalOnly = true;
  first.selection.quality = StreamQuality::Original;
  const auto progress = account->movies.progress(play);
  if (play.offlineOnly && progress) applyBookmark(about->title, progress->baseline);
  if (!play.fromStart) first.position = resume(item.position, duration, progress);
  auto key = saved.key();
  if (!initialTarget(first, *account, key, std::shared_ptr<const MovieTvVersion>(copy.movie, &version)))
    return MovieTvError{Reason::TrackUnavailable};
  auto input = localInput(copy, first, cancel);
  if (auto* error = std::get_if<MovieTvError>(&input)) return *error;
  auto opening = std::make_shared<StreamOpen>();
  opening->initial = std::get<PreparedStream>(std::move(input));
  auto& provider = opening->provider;
  provider.server = saved.server;
  provider.version = first.sources;
  provider.connected = [movies = account->movies, id = copy.id] { return movies.present(id); };
  provider.resolve = [copy, present = provider.connected](const StreamRequest& next, Cancel cancel)
      -> MovieTvResult<PreparedStream> {
    if (cancel || !present()) return MovieTvError{Reason::Unreachable};
    return localInput(copy, next, cancel);
  };
  auto playback = std::make_shared<MovieTvPlayback>();
  watch(*playback, account, std::move(source), play, about->title.item, duration, WatchInput::Copy);
  about->offline = true;
  about->offlineOnly = play.offlineOnly;
  about->offlinePoster = saved.posterPath(copy.root);
  playback->about = std::move(about);
  return openRequest(saved.locator(), std::move(key), std::move(opening), std::move(playback),
                     saved.timeline, item.duration, true);
}

// A saved subtitle that works on the original may not be available on
// HLS. Check the route locally, before a decision, selection or encoder.
void MovieTvAccess::checkSavedSubtitle(StreamRequest& request, const MovieTvVersion& version,
                                       const MovieTvPart& part) const {
  auto& id = request.selection.subtitle;
  if (!id || !request.subtitleChosen || !request.restored.subtitle) return;
  const bool external = request.restored.subtitle->source == TrackChoice::Source::External;
  if (!external && !part.selectedBurnOnly) return;
  const auto fallback = streamDefault(part, Type::Subtitle);
  if (!external && id == fallback) return;
  const int cap = origin_.route == MovieTvRoute::Relay ? client_.service().abilities.relayKbps : 0;
  const auto planned = planStream(version, part, request, decodes_, cap, client_.presets(server_));
  if (const auto* plan = std::get_if<StreamPlan>(&planned)) {
    if (external ? !plan->subtitle->reference.empty() : plan->route == StreamPlan::Route::Original) return;
  } else if (!external || std::get<MovieTvError>(planned).reason != Reason::TrackUnavailable) {
    return;
  }
  id = id == fallback ? std::nullopt : fallback;
  request.subtitleChosen = false;
}

MovieTvResult<PreparedStream> MovieTvAccess::prepare(const MovieTvTitle& title, const MovieTvVersion& version,
                                                      StreamRequest request, Cancel cancel) {
  if (cancel || disconnected_ || refused) return MovieTvError{Reason::Unreachable};
  const auto* selected = title.playItem(version);
  if (!selected) return MovieTvError{Reason::InvalidReply};
  if (!selected->playbackAllowed) return MovieTvError{Reason::PlaybackDenied};
  const auto duration = streamDuration(version, selected->duration);
  if (!duration) return MovieTvError{Reason::MultipleParts};
  const size_t i = streamPart(version, request.position);
  const auto& part = version.parts[i];
  if (request.part != part.id) return MovieTvError{Reason::InvalidReply};
  if (version.mvc) request.originalOnly = true;
  if (request.originalOnly) request.selection.quality = StreamQuality::Original;
  checkSavedSubtitle(request, version, part);
  auto reply = checked(client_.negotiate(server_, origin_, title, request, decodes_, cleanup_, cancel), cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  if (cancel || disconnected_ || refused) return MovieTvError{Reason::Unreachable};
  auto& delivery = std::get<MovieTvDelivery>(reply);
  auto& file = delivery.file;
  if (file.serverId != server_.id || file.item != title.item.id || file.version != version.id)
    return MovieTvError{Reason::InvalidReply};
  file.onRefused = [weak = weak_from_this()] {
    if (auto a = weak.lock()) a->refused = true;
  };
  PreparedStream result;
  result.target = std::move(delivery.target);
  auto& load = result.load;
  const auto& item = title.item;
  load.title = displayTitle(item, version);
  load.titleDuration = *duration;
  load.start = request.position;
  const auto& hls = delivery.hls;
  if (hls && request.originalOnly) return MovieTvError{Reason::OriginalRequired};
  if (version.parts.size() > 1 && (!hls || hls->scope == MovieTvDelivery::Hls::Scope::Part))
    load.part = streamPartSpan(version, i);
  if (request.selection.quality == StreamQuality::Automatic && (!hls || hls->activateBridge))
    result.received = std::make_shared<std::atomic<uint64_t>>(0);
  if (hls) {
    if (hls->path.empty() || !hls->lease) return MovieTvError{Reason::InvalidReply};
    if (hls->activateBridge) hls->activateBridge(file.onRefused, result.received);
    load.source.path = hls->path;
    load.refreshOnWake = true;
    load.segmentRetry = hls->segmentRetry;
    load.tunnelPort = hls->tunnelPort;
    result.output = hls->output;
    result.lease = hls->lease;
  } else {
    auto reader = checked(MovieTvStream::open(file, cancel, result.received), cancel);
    if (auto* error = std::get_if<MovieTvError>(&reader)) {
      if (request.originalOnly && error->reason == Reason::NoDirectPlay) return MovieTvError{Reason::OriginalRequired};
      return *error;
    }
    auto& original = std::get<MovieTvStream::Handle>(reader);
    load.source.path = original->locator();
    result.output = directOutput(version, part);
    result.lease = std::move(original);
  }
  load.tracks = tracksFor(part, request, std::move(file), !hls, cancel);
  if (refused) return MovieTvError{Reason::Refused};
  if (cancel || disconnected_) return MovieTvError{Reason::Unreachable};
  if (!load.tracks) return MovieTvError{Reason::TrackUnavailable};
  request.protectAudio = false;
  result.request = std::move(request);
  result.choices = streamChoices(part, std::move(delivery.qualities));
  // A split title's top-level rate can describe just its first file.
  const double seconds = part.duration > 0 ? part.duration : *duration;
  if (seconds > 0) result.sourceKbps = part.bytes * .008 / seconds;
  if (part.kbps > 0)
    result.sourceKbps = std::max(result.sourceKbps, double(part.kbps));
  else if (version.parts.size() == 1 || !result.sourceKbps)
    result.sourceKbps = std::max(result.sourceKbps, double(version.kbps));
  if (delivery.connectionKbps > 0 && (!result.sourceKbps || delivery.connectionKbps < result.sourceKbps))
    result.sourceKbps = delivery.connectionKbps;
  if (origin_.route == MovieTvRoute::Relay)
    result.sourceKbps = std::min(result.sourceKbps, double(client_.service().abilities.relayKbps));
  return result;
}

MovieTvResult<PreparedStream> MovieTvAccess::resolveAgain(const std::string& item, const MovieTvVersion& original,
                                                          const StreamRequest& request, Cancel cancel) {
  std::lock_guard lock(decisions_);
  if (cancel || disconnected_ || refused) return MovieTvError{Reason::Unreachable};
  auto detail = read(item, cancel);
  if (auto* error = std::get_if<MovieTvError>(&detail)) return *error;
  auto& title = std::get<MovieTvTitle>(detail);
  // Plex can accept a pick before we receive or validate its bytes. Only
  // the player's confirmed file may replace the current watch's selection.
  if (request.viewerPick) {
    for (auto& version : title.versions) {
      if (version.id != request.version || version.parts.size() != 1) continue;
      auto& tracks = version.parts.front().tracks;
      tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [](const auto& t) { return t.onDemand; }),
                   tracks.end());
    }
  }
  if (title.item.id != item || request.version != original.id) return MovieTvError{Reason::InvalidReply};
  const auto* v = title.version(original.id);
  if (!v) return MovieTvError{Reason::NoVersions};
  if (v->parts.size() != original.parts.size()) return MovieTvError{Reason::MultipleParts};
  for (size_t i = 0; i < v->parts.size(); ++i) {
    const auto& p = v->parts[i];
    if (p.id != original.parts[i].id || p.sourceId != original.parts[i].sourceId)
      return MovieTvError{Reason::InvalidReply};
    if (v->parts.size() > 1 && p.duration != original.parts[i].duration)
      return MovieTvError{Reason::MultipleParts};
  }
  auto next = request;
  if (!streamTarget(next, *v)) return MovieTvError{Reason::TrackUnavailable};
  next.sources = std::make_shared<const MovieTvVersion>(*v);
  return prepare(title, *v, std::move(next), cancel);
}

MovieTvResult<OpenRequest> MovieTvAccess::resolve(const MovieTvPlay& play, Cancel cancel) {
  std::lock_guard lock(decisions_);
  if (refused || disconnected_ || cancel) return MovieTvError{Reason::Unreachable};
  if (play.server != server_.id) return MovieTvError{Reason::InvalidAddress};
  // With an explicit version, the navigation row may not own the bookmark.
  auto reply = play.version.empty() ? detail(play, cancel) : read(play.item, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  auto about = std::make_shared<MovieTvAbout>();
  auto& title = about->title;
  title = std::get<MovieTvTitle>(std::move(reply));
  title.item.playlist = play.playlist;
  const auto& item = title.item;
  const auto* chosen = title.version(play.version);
  if (!chosen || chosen->id.empty() || chosen->parts.empty()) return MovieTvError{Reason::NoVersions};
  const auto* selected = title.playItem(*chosen);
  if (!selected) return MovieTvError{Reason::InvalidReply};
  if (!selected->playbackAllowed) return MovieTvError{Reason::PlaybackDenied};
  std::set<std::string> ids;
  for (const auto& part : chosen->parts)
    if (part.id.empty() || !ids.insert(part.id).second) return MovieTvError{Reason::InvalidReply};
  const auto duration = streamDuration(*chosen, selected->duration);
  if (!duration) return MovieTvError{Reason::MultipleParts};
  // The chosen cut may have its own bookmark. Navigation still checks
  // the original row and its occurrence, not this playback identity.
  const MovieTvPlay current{play.server, selected->id, chosen->id, play.fromStart, play.playlist, false, play.episodes};
  about->serverId = current.server;
  about->service = server_.service;
  about->itemId = current.item;
  about->versionId = current.version;
  auto position = selected->position;
  if (!play.version.empty() && account_->movies.progress(current)) {
    auto fresh = detail(current, cancel);
    if (auto* error = std::get_if<MovieTvError>(&fresh)) return *error;
    const auto* cut = matchingCut(std::get<MovieTvTitle>(fresh), *chosen);
    if (!cut) return MovieTvError{Reason::NoVersions};
    if (!cut->playbackAllowed) return MovieTvError{Reason::PlaybackDenied};
    position = cut->position;  // confirmation can retire the last saved row
  }
  if (auto copy = account_->movies.copy(current); copy && matchesCopy(*copy, *chosen))
    return fromCopy(account_, current, *copy, std::move(about), weak_from_this(), cancel);
  checkDownloads(title);
  auto path = movieTvLocator(server_.id, current.item, chosen->id, chosen->parts.front().name);
  if (path.empty()) return MovieTvError{Reason::InvalidReply};
  const auto prefs = std::atomic_load(&preferences_);
  const auto& abilities = client_.service().abilities;
  StreamRequest first;
  first.version = chosen->id;
  first.originalOnly = chosen->mvc;
  first.selection.quality = abilities.streamQuality ? prefs->quality : StreamQuality::Original;
  first.capKbps = abilities.streamQuality ? prefs->capKbps : 0;
  if (!current.fromStart) first.position = resume(position, *duration, account_->movies.progress(current));
  auto key = current.key(server_.service);
  if (!initialTarget(first, *account_, key, std::shared_ptr<const MovieTvVersion>(about, chosen)))
    return MovieTvError{Reason::TrackUnavailable};
  auto input = prepare(title, *chosen, first, cancel);
  if (auto* error = std::get_if<MovieTvError>(&input); error && streamFallback(first, error->reason))
    input = prepare(title, *chosen, first, cancel);
  if (auto* error = std::get_if<MovieTvError>(&input)) return *error;
  auto timeline = checked(client_.timeline(server_, origin_, title, *chosen, cancel), cancel);
  if (auto* error = std::get_if<MovieTvError>(&timeline)) return *error;
  if (refused) return MovieTvError{Reason::Refused};
  if (cancel || disconnected_) return MovieTvError{Reason::Unreachable};

  const auto weak = weak_from_this();
  auto opening = std::make_shared<StreamOpen>();
  opening->initial = std::get<PreparedStream>(std::move(input));
  auto& provider = opening->provider;
  provider.server = server_.id;
  provider.version = first.sources;
  provider.connected = [account = account_, generation = streamGeneration_] {
    return account->streamGeneration == generation;
  };
  auto access = [account = account_, generation = streamGeneration_] {
    auto a = account->current();
    return a && a->streamGeneration_ == generation ? a : nullptr;
  };
  provider.resolve = [access, id = item.id, version = provider.version](const StreamRequest& next, Cancel cancel)
      -> MovieTvResult<PreparedStream> {
    if (auto a = access()) return a->resolveAgain(id, *version, next, cancel);
    return MovieTvError{Reason::Unreachable};
  };
  provider.subtitles = bindSubtitles(abilities, title, current, *chosen,
      [access, current, version = provider.version, type = selected->type,
       episode = std::make_tuple(selected->showId, selected->seasonId, selected->season, selected->episode)](
          const std::string& language, Cancel cancel, DirectSubtitles direct, uint64_t imdb, uint64_t tmdb)
          -> SubtitleSearch::Result<SubtitleSearch::Matches> {
        using Error = SubtitleSearch::Error;
        auto a = access();
        if (!a || cancel) return Error::Unavailable;
        // Only an explicit Direct search on a sibling needs its own public ids.
        // read() checks the requested item without reconciling progress.
        if (direct.find && !imdb && !tmdb) {
          auto fresh = a->read(current.item, cancel);
          if (cancel || access() != a) return Error::Expired;
          const auto* sibling = std::get_if<MovieTvTitle>(&fresh);
          if (!sibling || (sibling->playItems.empty() && sibling->versions.size() != 1)) return Error::Unavailable;
          const auto* cut = matchingCut(*sibling, *version);
          if (!cut || cut->type != type || !cut->playbackAllowed) return Error::Unavailable;
          if (type == MovieTvItem::Type::Episode &&
              std::tie(cut->showId, cut->seasonId, cut->season, cut->episode) != episode)
            return Error::Unavailable;
          std::tie(imdb, tmdb) = subtitleIds(*sibling);
          if (!imdb && !tmdb) return Error::Unavailable;
        }
        auto reply = direct.find ? direct.find(type, imdb, tmdb, language, cancel)
                                 : a->client_.findSubtitles(a->server_, a->origin_, current,
                                                            version->parts.front(), language, cancel);
        if (cancel || access() != a) return Error::Expired;
        if (auto* error = std::get_if<Error>(&reply)) return *error;
        auto& hits = std::get<SubtitleSearch::Hits>(reply);
        if (hits.size() > 32) hits.resize(32);
        SubtitleSearch::Matches matches;
        matches.hits = std::make_shared<const SubtitleSearch::Hits>(std::move(hits));
        // A reconnect can keep the same account generation. A result
        // issued by the previous connection must still expire.
        matches.fetch = [access, issued = a->weak_from_this(), current, version, direct, list = matches.hits]
                        (size_t index, Cancel stop) -> SubtitleSearch::Result<SubtitleFile> {
          auto owner = issued.lock();
          if (stop || !owner || access() != owner) return Error::Expired;
          if (index >= list->size()) return Error::Failed;
          const auto& hit = (*list)[index];
          if (hit.reference.empty()) return Error::Failed;
          const auto file = direct.fetch ? numericId(hit.reference) : 0;
          if (direct.fetch && !file) return Error::Failed;
          std::unique_lock lock(owner->decisions_, std::defer_lock);
          if (!direct.fetch && owner->client_.service().abilities.subtitles == MovieTvAbilities::Subtitles::ViewerSelection) {
            lock.lock();
            if (stop || access() != owner) return Error::Expired;
          }
          auto result = direct.fetch ? direct.fetch(file, stop)
                                     : owner->client_.fetchSubtitle(owner->server_, owner->origin_, current,
                                                                    version->parts.front(), hit, stop);
          if (stop || access() != owner) return Error::Expired;
          if (direct.fetch) {
            if (auto* sub = std::get_if<SubtitleFile>(&result)) sub->lang = hit.language;
          }
          return result;
        };
        return matches;
      }, openSubtitles());
  auto playback = std::make_shared<MovieTvPlayback>();
  playback->about = std::move(about);
  watch(*playback, account_, weak, current, item, *duration, WatchInput::Stream);
  const auto indexed = [](const MovieTvPart& p) { return !p.previewIndex.empty(); };
  if (abilities.seekImages && std::any_of(chosen->parts.begin(), chosen->parts.end(), indexed)) {
    if (auto read = client_.preview(current)) {
      auto preview = std::make_shared<MovieTvPreview>();
      preview->version = provider.version;
      preview->read = [access, version = provider.version, read = std::move(read)]
                      (size_t i, int64_t ms, Cancel cancel) -> MovieTvPreview::Result {
        auto a = access();
        if (!a || cancel) return MovieTvError{Reason::Unreachable};
        if (i >= version->parts.size() || version->parts[i].previewIndex.empty() || ms < 0)
          return std::optional<MovieTvPreview::Image>{};
        auto result = read(a->server_, a->origin_, version->parts[i], ms, cancel);
        if (a->disconnected_ || cancel) return MovieTvError{Reason::Unreachable};
        if (auto* error = std::get_if<MovieTvError>(&result); error && error->reason == Reason::Refused)
          a->refused = true;
        if (a->refused) return MovieTvError{Reason::Refused};
        return result;
      };
      playback->preview = std::move(preview);
    }
  }
  return openRequest(std::move(path), std::move(key), std::move(opening), std::move(playback),
                     std::get<TitleTimeline>(std::move(timeline)), selected->duration, abilities.segments);
}
