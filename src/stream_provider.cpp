// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_provider.h"
#include "file_util.h"
#include "value_ranges.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>
#include <utility>

namespace {

// Only these original pairs have height-only names on disk and on the socket.
constexpr StreamQuality kLegacyPresets[] = {
    StreamQuality::preset(2160, 20000), StreamQuality::preset(1080, 8000),
    StreamQuality::preset(720, 4000), StreamQuality::preset(480, 2000),
    StreamQuality::preset(360, 1000)};

int positiveDecimal(std::string_view text) {
  if (text.empty() || text.front() == '0') return 0;
  int n = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, n);
  return parsed.ec == std::errc() && parsed.ptr == end && n > 0 ? n : 0;
}

}  // namespace

bool StreamQuality::valid() const {
  if (!isPreset()) return lines == 0 && kbps == 0;
  return lines >= 0 && lines <= value_range::kStreamHeight.most && kbps > 0 && kbps <= kMaxStreamKbps;
}

bool legacyStreamQuality(StreamQuality quality) {
  for (const auto q : kLegacyPresets)
    if (q == quality) return true;
  return false;
}

std::string streamQualityName(StreamQuality quality) {
  if (quality == StreamQuality::Automatic) return "automatic";
  if (quality == StreamQuality::Original) return "original";
  if (!quality.valid()) return {};
  if (!quality.lines) return "rate-" + std::to_string(quality.kbps);
  auto name = std::to_string(quality.lines) + "p";
  if (!legacyStreamQuality(quality)) name += "-" + std::to_string(quality.kbps);
  return name;
}

std::optional<StreamQuality> streamQualityFromName(const std::string& name) {
  if (name == "automatic") return StreamQuality::Automatic;
  if (name == "original") return StreamQuality::Original;
  std::string_view text(name);
  int lines = 0;
  if (text.substr(0, 5) == "rate-") {
    text.remove_prefix(5);
  } else {
    const auto p = text.find('p');
    if (p == text.npos) return {};
    lines = positiveDecimal(text.substr(0, p));
    if (!lines) return {};
    text.remove_prefix(p + 1);
    if (text.empty()) {
      for (const auto q : kLegacyPresets)
        if (q.lines == lines) return q;
      return {};
    }
    if (text.front() != '-') return {};
    text.remove_prefix(1);
  }
  const auto quality = StreamQuality::preset(lines, positiveDecimal(text));
  if (!quality.valid()) return {};
  return quality;
}

bool streamSettingAllowed(const StreamPresets& presets, const StreamSetting& setting) {
  if (const auto* q = std::get_if<StreamQuality>(&setting.value))
    return q->valid() && (!q->isPreset() || std::find(presets.begin(), presets.end(), *q) != presets.end());
  const int cap = std::get<StreamSetting::Cap>(setting.value).kbps;
  return !cap || std::any_of(presets.begin(), presets.end(), [cap](StreamQuality q) {
    return q.valid() && q.kbps == cap;
  });
}

bool PlayerLoad::Part::contains(double t, double duration) const {
  return t >= begin && (t < end || (end == duration && t == duration));
}

bool streamFallback(StreamRequest& request, StreamMode failed) {
  if (request.originalOnly || request.selection.quality != StreamQuality::Automatic ||
      request.fallbackFrom || failed == StreamMode::Transcode) return false;
  request.fallbackFrom = failed;
  request.reason = StreamRequest::Reason::Fallback;
  return true;
}

bool streamFallback(StreamRequest& request, MovieTvError::Reason failure) {
  if (failure == MovieTvError::Reason::NoDirectPlay)
    return streamFallback(request, StreamMode::DirectPlay);
  if (failure == MovieTvError::Reason::VideoCopyFailed)
    return streamFallback(request, StreamMode::Remux);
  return false;
}

std::optional<double> streamDuration(const MovieTvVersion& version, double itemDuration) {
  if (version.parts.empty()) return {};
  const auto valid = [](double d) { return d > 0 && std::isfinite(d); };
  const double duration = valid(version.duration) ? version.duration : itemDuration;
  if (version.parts.size() == 1) {
    const double part = version.parts.front().duration;
    return valid(duration) ? duration : valid(part) ? part : 0;
  }
  double total = 0;
  for (const auto& part : version.parts) {
    if (!(part.duration > 0)) return {};
    total += part.duration;
  }
  // A rounded total is fine. Never infer a part boundary from the player.
  if (!std::isfinite(total) || (valid(duration) && std::abs(total - duration) > 1)) return {};
  return total;
}

size_t streamPart(const MovieTvVersion& version, double position) {
  double end = 0;
  for (size_t i = 0; i + 1 < version.parts.size(); ++i) {
    end += version.parts[i].duration;
    if (position < end) return i;
  }
  return version.parts.size() - 1;
}

PlayerLoad::Part streamPartSpan(const MovieTvVersion& version, size_t i) {
  double begin = 0;
  for (size_t n = 0; n < i; ++n) begin += version.parts[n].duration;
  return {begin, begin + version.parts[i].duration};
}

StreamChoices streamChoices(const MovieTvPart& part, std::vector<StreamQuality> qualities) {
  StreamChoices choices;
  choices.qualities = std::move(qualities);
  for (const auto& track : part.tracks) {
    if (track.id.empty() || track.type == MovieTvTrack::Type::Video) continue;
    auto& list = track.type == MovieTvTrack::Type::Audio ? choices.audio : choices.subtitles;
    list.push_back({track.id, track.name, track.language, track.codec, track.external ? std::nullopt : track.index});
  }
  return choices;
}

void StreamRequest::chooseAudio(std::string id) {
  selection.audio = std::move(id);
  audioChosen = true;
  restored.audio.reset();
}

void StreamRequest::chooseSubtitle(std::optional<std::string> id) {
  selection.subtitle = std::move(id);
  subtitleChosen = true;
  restored.subtitle.reset();
}

namespace {
using Type = MovieTvTrack::Type;

TrackChoice describe(const MovieTvTrack& t) {
  TrackChoice choice;
  choice.source = t.external ? TrackChoice::Source::External : TrackChoice::Source::Embedded;
  choice.lang = lowerCase(t.language);
  choice.codec = lowerCase(t.codec);
  choice.title = foldFileName(t.title);
  choice.forced = t.forced;
  choice.hearingImpaired = t.hearingImpaired;
  choice.visualImpaired = t.visualImpaired;
  choice.channels = t.channels;
  return choice;
}

const MovieTvTrack* byId(const MovieTvPart& part, Type type, const std::string& id) {
  if (id.empty() || type == Type::Video) return nullptr;
  const MovieTvTrack* found = nullptr;
  for (const auto& t : part.tracks) {
    if (t.type != type || t.id != id) continue;
    if (found) return nullptr;
    found = &t;
  }
  return found;
}

std::vector<const MovieTvTrack*> matching(const MovieTvPart& part, Type type, const TrackChoice& choice) {
  std::vector<const MovieTvTrack*> found;
  for (const auto& t : part.tracks)
    if (t.type == type && !t.id.empty() && choice.matches(describe(t))) found.push_back(&t);
  return found;
}

const MovieTvTrack* match(const MovieTvPart& part, Type type, const TrackChoice& choice) {
  const auto* found = choice.among(matching(part, type, choice));
  return found ? byId(part, type, found->id) : nullptr;
}

// One of the part's tracks.
TrackChoice describe(const MovieTvTrack& track, const MovieTvPart& part) {
  TrackChoice choice = describe(track);
  choice.keepPlace(track, matching(part, track.type, choice));
  return choice;
}

// A current pick is strict. A saved preference can miss on one part
// without losing the preference for the following part.
bool bindTrack(const MovieTvPart& from, const MovieTvPart& to, Type type,
               const std::optional<TrackChoice>& saved, bool& chosen,
               std::optional<std::string>& id, bool protect = false) {
  if (protect || (chosen && !saved)) {
    if (!id) return !protect || !streamDefault(to, type);
    const auto* old = byId(from, type, *id);
    if (!old) return false;
    // Two originals can have identical descriptions. On a refresh of
    // this part the viewer's exact pick still distinguishes them.
    if (from.id == to.id) {
      const auto* same = byId(to, type, *id);
      if (same && same->index == old->index && same->external == old->external &&
          same->language == old->language && same->codec == old->codec && same->title == old->title &&
          same->channels == old->channels && same->forced == old->forced &&
          same->hearingImpaired == old->hearingImpaired && same->visualImpaired == old->visualImpaired)
        return true;
    }
    const auto* fresh = match(to, type, describe(*old, from));
    if (!fresh) return false;
    id = fresh->id;
    return true;
  }
  id.reset();
  if (saved) {
    chosen = true;
    if (saved->source == TrackChoice::Source::Off || !saved->file.empty()) return true;
    if (const auto* t = match(to, type, *saved)) {
      id = t->id;
      return true;
    }
  }
  chosen = false;
  id = streamDefault(to, type);
  return true;
}
}  // namespace

std::optional<std::string> streamDefault(const MovieTvPart& part, Type type) {
  for (const auto& t : part.tracks)
    if (t.type == type && t.selected && !t.id.empty()) return t.id;
  return {};
}

std::optional<TrackChoice> streamTrackChoice(const StreamRequest& request, Type type, const std::string& id) {
  if (!request.sources) return {};
  for (const auto& part : request.sources->parts) {
    if (part.id != request.part) continue;
    if (const auto* track = byId(part, type, id)) return describe(*track, part);
  }
  return {};
}

bool streamTarget(StreamRequest& request, const MovieTvVersion& version) {
  if (version.parts.empty()) return false;
  const auto& to = version.parts[streamPart(version, request.position)];
  const auto& source = request.sources ? *request.sources : version;
  const bool changedPart = request.part != to.id;
  if (!changedPart && &source == &version) return true;
  const auto from = std::find_if(source.parts.begin(), source.parts.end(),
                                 [&](const auto& part) { return part.id == request.part; });
  if (from == source.parts.end() && !request.part.empty()) return false;
  const auto& previous = from == source.parts.end() ? to : *from;
  auto selection = request.selection;
  bool audio = request.audioChosen, subtitle = request.subtitleChosen;
  if (!bindTrack(previous, to, Type::Audio, request.restored.audio, audio, selection.audio, request.protectAudio) ||
      !bindTrack(previous, to, Type::Subtitle, request.restored.subtitle, subtitle, selection.subtitle))
    return false;
  request.selection = std::move(selection);
  request.audioChosen = audio;
  request.subtitleChosen = subtitle;
  if (changedPart) request.adaptive = StreamQuality::Automatic;
  request.part = to.id;
  return true;
}
