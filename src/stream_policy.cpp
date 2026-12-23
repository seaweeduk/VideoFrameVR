// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stream_policy.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>

namespace {

using Track = MovieTvTrack;
using Type = Track::Type;
using Quality = StreamQuality;
using Route = StreamPlan::Route;
using Reason = MovieTvError::Reason;

template <class T>
bool contains(const std::vector<T>& values, const T& value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

std::string lower(std::string value) {
  for (auto& c : value) c = std::tolower(static_cast<unsigned char>(c));
  return value;
}

// Missing facts are not a reason to replace the original.
bool supported(const std::vector<std::string>& names, const std::string& value) {
  const auto key = lower(value);
  return key.empty() || key == "unknown" || contains(names, key);
}

bool selectTracks(StreamPlan& plan, const MovieTvPart& part, const StreamSelection& selection) {
  for (const auto& track : part.tracks) {
    if (track.type == Type::Video) {
      if (plan.video && plan.video->selected && track.selected) return false;
      if (!plan.video || track.selected) plan.video = &track;
    } else if (track.type == Type::Audio && (selection.audio ? selection.audio == track.id : track.selected)) {
      if (plan.audio || track.id.empty()) return false;
      plan.audio = &track;
    } else if (track.type == Type::Subtitle && selection.subtitle == track.id) {
      if (plan.subtitle || track.id.empty()) return false;
      plan.subtitle = &track;
    }
  }
  return (!selection.audio || plan.audio) && (!selection.subtitle || plan.subtitle);
}

double frameRate(const std::string& rate) {
  double fps = 0;
  const auto end = rate.data() + rate.size();
  const auto parsed = std::from_chars(rate.data(), end, fps);
  if (parsed.ec != std::errc() || !(fps > 0 && fps < 1000)) return 0;
  return parsed.ptr == end || (parsed.ptr + 1 == end && *parsed.ptr == 'p') ? fps : 0;
}

int ceiling(int user, int connection) {
  if (!user || !connection) return std::max(user, connection);
  return std::min(user, connection);
}

bool overRate(const MovieTvVersion& version, const MovieTvPart& part, int kbps) {
  if (!kbps) return false;
  if (version.kbps > kbps) return true;
  const double seconds = part.duration > 0 ? part.duration : version.duration;
  if (seconds > 0 && std::isfinite(seconds) && part.bytes) return part.bytes * .008 / seconds > kbps;
  return version.kbps <= 0;  // can't guarantee an unknown input rate under a hard cap
}

}  // namespace

bool canPlayVideo(const DecodeLimits& limits, const MovieTvTrack& video, int width, int height) {
  const auto transfer = lower(video.transfer);
  if ((!limits.pq && (transfer == "smpte2084" || transfer == "pq")) ||
      (!limits.hlg && (transfer == "arib-std-b67" || transfer == "hlg")) ||
      (video.dolbyVisionProfile && !contains(limits.dolbyVisionBase, video.dolbyVisionProfile)))
    return false;
  auto profile = lower(video.profile);
  profile.erase(std::remove_if(profile.begin(), profile.end(), [](char c) {
    return c == ' ' || c == '-' || c == '_';
  }), profile.end());
  const int depth = std::max(video.bitDepth, profile == "main10" || profile == "profile2" ? 10 : 0);
  const auto codec = lower(video.codec);
  for (const auto& route : limits.video) {
    if (!codec.empty() && codec != "unknown" && codec != route.codec) continue;
    if (!route.profiles.empty() && !supported(route.profiles, profile)) continue;
    if (depth <= route.bits && width <= route.width && height <= route.height && video.fps <= route.fps)
      return true;
  }
  return false;
}

MovieTvResult<StreamPlan> planDownload(const MovieTvVersion& version, const Decodes& decodes,
                                      const MovieTvAbilities& abilities) {
  if (version.parts.empty()) return MovieTvError{Reason::NoVersions};
  if (version.parts.size() != 1) return MovieTvError{Reason::MultipleParts};
  const auto& part = version.parts.front();
  // Automatic without a cap checks the native route. Forcing Original
  // would bypass the device limits, as it does for streaming.
  StreamRequest request;
  for (const auto& track : part.tracks)
    if (track.selected && track.type == Type::Subtitle) request.selection.subtitle = track.id;
  auto result = planStream(version, part, request, decodes, 0, {});
  const auto* plan = std::get_if<StreamPlan>(&result);
  if (!plan) return result;
  if (plan->route != Route::Original) return MovieTvError{Reason::NoDirectPlay};
  if (abilities.requiresEmbeddedDownloadTracks) {
    if (!plan->video || plan->video->external || plan->video->codec.empty() || part.container.empty())
      return MovieTvError{Reason::NoDirectPlay};
    if (plan->audio && (plan->audio->external || plan->audio->codec.empty()))
      return MovieTvError{Reason::TrackUnavailable};
  }
  return result;
}

MovieTvResult<StreamPlan> planStream(const MovieTvVersion& version, const MovieTvPart& part,
                                    const StreamRequest& request, const Decodes& decodes,
                                    int connectionKbps, const StreamPresets& presets) {
  StreamPlan plan;
  const auto& pick = request.selection;
  if (!selectTracks(plan, part, pick)) return MovieTvError{Reason::TrackUnavailable};
  const auto* limits = decodes.limits.get();
  const bool mvc = request.originalOnly || version.mvc;
  if (mvc && limits && !limits->mvcOriginal) return MovieTvError{Reason::OriginalRequired};
  plan.kbps = connectionKbps;
  if (!mvc) plan.qualities.push_back(Quality::Automatic);
  if (!overRate(version, part, connectionKbps)) plan.qualities.push_back(Quality::Original);
  else if (mvc || pick.quality == Quality::Original) return MovieTvError{Reason::RouteLimit};
  if (mvc) return plan;

  for (const auto q : presets) {
    if (!q.isPreset() || !q.valid() || (connectionKbps && q.kbps > connectionKbps)) continue;
    if (!contains(plan.qualities, q)) plan.qualities.push_back(q);
  }
  if (pick.quality == Quality::Original) return plan;
  const bool automatic = pick.quality == Quality::Automatic;
  if (automatic) {
    plan.kbps = ceiling(request.capKbps, connectionKbps);
    const auto target = request.adaptive;
    if (target.isPreset()) {
      // Grants and the route can change between sampling and negotiation.
      if (!contains(plan.qualities, target) || (plan.kbps && target.kbps > plan.kbps))
        return MovieTvError{Reason::NoTranscode};
      plan.kbps = target.kbps;
      plan.lines = target.lines;
    }
  } else {
    if (connectionKbps && pick.quality.kbps > connectionKbps) return MovieTvError{Reason::RouteLimit};
    if (!contains(plan.qualities, pick.quality)) return MovieTvError{Reason::NoTranscode};
    plan.kbps = pick.quality.kbps;
    plan.lines = pick.quality.lines;
  }
  const auto failed = automatic ? request.fallbackFrom : std::nullopt;
  if (failed == StreamMode::Transcode) return MovieTvError{Reason::NoTranscode};

  MovieTvTrack video = plan.video ? *plan.video : MovieTvTrack{};
  if (video.codec.empty()) video.codec = version.video;
  if (!video.fps) video.fps = frameRate(version.frameRate);
  const auto& audio = plan.audio && !plan.audio->codec.empty() ? plan.audio->codec : version.audio;
  const int channels = plan.audio && plan.audio->channels ? plan.audio->channels : version.channels;
  plan.convertAudio = limits && (!supported(limits->audio, audio) || channels > limits->audioChannels);
  const bool encode = (failed && failed != StreamMode::DirectPlay) ||
                      (plan.lines && (!version.height || version.height > plan.lines)) ||
                      overRate(version, part, plan.kbps) ||
                      (limits && !canPlayVideo(*limits, video, version.width, version.height));
  const bool subtitle = limits && plan.subtitle && !supported(limits->subtitles, plan.subtitle->codec);
  if (subtitle && plan.subtitle->external) return MovieTvError{Reason::TrackUnavailable};
  if (encode || subtitle) plan.route = Route::Encode;
  else if (failed || plan.convertAudio || (limits && !supported(limits->containers, version.container)))
    plan.route = Route::CopyVideo;
  return plan;
}
