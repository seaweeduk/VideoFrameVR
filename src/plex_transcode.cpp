// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_transcode.h"

#include "plex_client.h"
#include "plex_direct.h"
#include "plex_hls.h"
#include "plex_home.h"
#include "plex_request.h"
#include "plex_tunnel.h"
#include "stream_policy.h"

#include <glib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace plex {
namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using Scope = MovieTvDelivery::Hls::Scope;
using Route = StreamPlan::Route;
using Track = MovieTvTrack;
using Type = Track::Type;
using server_json::array;
using server_json::flag;
using server_json::json;
using server_json::member;
using server_json::number;
using server_json::text;

StreamPresets filePresets(StreamPresets presets, const MovieTvVersion& version, StreamQuality selected) {
  if (presets.empty()) return {};
  // A cropped 1920x800 film still belongs to the 1080p class. Retain a
  // saved ceiling above this title, but never add it to the server list.
  presets.erase(std::remove_if(presets.begin(), presets.end(), [&](StreamQuality q) {
    return q != selected && q.lines > version.height && q.lines * 16 > int64_t(version.width) * 9;
  }), presets.end());
  if (legacyStreamQuality(selected) && std::find(presets.begin(), presets.end(), selected) == presets.end())
    presets.push_back(selected);
  return presets;
}

template <class Rows>
size_t indexOf(const Rows& rows, const std::string& key) {
  size_t result = rows.size();
  for (size_t i = 0; i < rows.size(); ++i) {
    if (rows[i].id != key) continue;
    if (result != rows.size()) return rows.size();
    result = i;
  }
  return result;
}

// A join doesn't preserve part-specific subtitle clocks. Plex also forces
// both streams through its encoders, even if directStream was requested.
bool canJoin(const MovieTvVersion& version, const StreamPlan& plan, const StreamRequest& request) {
  if (plan.route != Route::Encode || version.parts.size() < 2 || plan.subtitle) return false;
  // A preference missing here can be available again on the next part.
  if ((request.restored.audio && !request.audioChosen) ||
      (request.restored.subtitle && !request.subtitleChosen)) return false;
  if (!plan.video || (!plan.audio && !version.audio.empty())) return false;
  if (plan.audio && !plan.audio->selected) return false;
  for (const auto& part : version.parts) {
    if (!validId(part.id) || !(part.duration > 0 && std::isfinite(part.duration))) return false;
    int matches = 0, videos = 0;
    for (const auto& track : part.tracks) {
      if (track.type == Type::Subtitle && track.selected) return false;
      if (track.type == Type::Video) {
        if (!validId(track.id) || track.codec != plan.video->codec || track.profile != plan.video->profile ||
            track.bitDepth != plan.video->bitDepth || track.dolbyVisionProfile != plan.video->dolbyVisionProfile ||
            track.transfer != plan.video->transfer) return false;
        ++videos;
      }
      if (track.type != Type::Audio) continue;
      if (!plan.audio) return false;
      const bool same = track.language == plan.audio->language && track.title == plan.audio->title &&
                        track.forced == plan.audio->forced && track.visualImpaired == plan.audio->visualImpaired &&
                        track.hearingImpaired == plan.audio->hearingImpaired &&
                        track.codec == plan.audio->codec && track.channels == plan.audio->channels &&
                        track.external == plan.audio->external;
      if (same != track.selected || (same && !validId(track.id))) return false;
      if (same) ++matches;
    }
    if (videos != 1 || matches != (plan.audio ? 1 : 0)) return false;
  }
  return true;
}

const Track* selected(const MovieTvPart& part, Type type) {
  for (const auto& track : part.tracks)
    if (track.type == type && track.selected) return &track;
  return nullptr;
}

struct Attempt {
  const MovieTvVersion& version;
  size_t media, part;
  StreamPlan plan;
  const DecodeLimits* limits;
  const DecodeLimits::Video *avc = nullptr, *hevc = nullptr;

  bool burn() const { return plan.subtitle && !plan.subtitle->external; }
  bool encode() const { return plan.route == Route::Encode; }
  Reason failure() const { return encode() ? Reason::NoTranscode : Reason::VideoCopyFailed; }
  const std::string& codec() const {
    return plan.video && !plan.video->codec.empty() ? plan.video->codec : version.video;
  }
};

int targetBits(std::string_view codec) {
  return codec == "hevc" ? 10 : 8;
}

// PMS can choose Main 10 even for a rate labelled 1080p. Advertise one
// real route, never the width of an 8-bit decoder with another's depth.
const DecodeLimits::Video* encodeRoute(const DecodeLimits& limits, std::string_view codec) {
  for (const auto& route : limits.video) {
    if (route.codec != codec || route.bits < targetBits(codec) ||
        route.width <= 0 || route.height <= 0 || !(route.fps > 0))
      continue;
    if (route.codec == "hevc" && !route.profiles.empty() &&
        std::find(route.profiles.begin(), route.profiles.end(), "main10") == route.profiles.end()) continue;
    return &route;
  }
  return nullptr;
}

std::optional<Error> prepareHls(Attempt& attempt, const StreamRequest& request) {
  auto& plan = attempt.plan;
  if (plan.subtitle && plan.subtitle->external && plan.subtitle->reference.empty())
    return Error{Reason::TrackUnavailable};
  if (attempt.burn()) {
    if (!plan.subtitle->selected && !request.subtitleChosen) return Error{Reason::TrackUnavailable};
    plan.route = Route::Encode;
  }
  // MPEG-TS video copy is a different constraint from local file support.
  const auto& codec = attempt.codec();
  if (!codec.empty() && codec != "unknown" && codec != "h264" && codec != "hevc") plan.route = Route::Encode;
  if (plan.audio && !plan.audio->selected && (!request.audioChosen || request.protectAudio))
    return Error{Reason::TrackUnavailable};
  if (attempt.encode()) {
    if (!plan.video || !validId(plan.video->id)) return Error{Reason::InvalidReply};
    if (!attempt.limits) return Error{Reason::NoTranscode};
    attempt.avc = encodeRoute(*attempt.limits, "h264");
    if (!attempt.avc) return Error{Reason::NoTranscode};
    attempt.hevc = encodeRoute(*attempt.limits, "hevc");
  }
  return {};
}

void addLimits(std::string& profile, const DecodeLimits::Video& route) {
  const auto bound = [&](const char* field, int value) {
    profile += "+add-limitation(scope=videoCodec&scopeName=" + route.codec +
               "&type=upperBound&name=video." + field + "&value=" + std::to_string(value) + "&replace=true)";
  };
  bound("width", route.width);
  bound("height", route.height);
  bound("bitDepth", targetBits(route.codec));
}

std::string profileExtra(const Attempt& attempt) {
  const bool hevc = attempt.encode() ? attempt.hevc != nullptr : attempt.codec() == "hevc";
  std::string profile = "X-Plex-Client-Profile-Extra: add-transcode-target(type=videoProfile"
                        "&context=streaming&protocol=hls&container=mpegts&videoCodec=";
  if (hevc) profile += "hevc,";
  profile += "h264&audioCodec=aac,ac3)";
  if (!attempt.encode()) return profile;
  addLimits(profile, *attempt.avc);
  if (attempt.hevc) {
    addLimits(profile, *attempt.hevc);
    profile += "+add-limitation(scope=videoTranscodeTarget&scopeName=hevc&scopeType=videoCodec"
               "&context=streaming&protocol=hls&type=match&name=video.colorTrc"
               "&list=bt709|bt470m|bt470bg|smpte170m|smpte240m|bt2020-10";
    if (attempt.limits->pq) profile += "|smpte2084";
    profile += "&isRequired=false)";
  }
  return profile;
}

HlsRequest hlsRequest(const Attempt& attempt, const std::string& item, const MovieTvOrigin& origin,
                      const StreamRequest& request) {
  HlsRequest result;
  auto* uuid = g_uuid_string_random();
  result.session = uuid;
  g_free(uuid);
  const auto& plan = attempt.plan;
  if (origin.route == MovieTvRoute::Relay) result.hardKbps = plan.kbps;
  // The decision only reports rates for one part. On a capped route
  // verify each part before playing it, even when converting video.
  const bool join = !result.hardKbps && canJoin(attempt.version, plan, request);
  if (join) result.scope = Scope::Title;
  result.headers = {"X-Plex-Client-Profile-Name: Generic", "X-Plex-Session-Identifier: " + result.session,
                    profileExtra(attempt)};
  auto& query = result.query;
  query = "?path=%2Flibrary%2Fmetadata%2F" + item + "&mediaIndex=" + std::to_string(attempt.media) +
          "&partIndex=" + (join ? "-1" : std::to_string(attempt.part)) +
          "&protocol=hls&hasMDE=1&location=" + location(origin) +
          "&directPlay=0&secondsPerSegment=4&session=" + result.session +
          "&subtitles=" + (attempt.burn() ? "burn" : "none") + "&directStream=" + (attempt.encode() ? "0" : "1") +
          "&directStreamAudio=" + (plan.convertAudio ? "0" : "1");
  if (plan.kbps) {
    query += "&maxVideoBitrate=" + std::to_string(plan.kbps);
    // For encodes the lines are a menu label. Let PMS allocate the
    // combined budget and choose the picture size for the selected codec.
    if (!attempt.encode() && plan.kbps > 96) {
      const int audio = std::min(384, plan.kbps / 5);
      query += "&videoBitrate=" + std::to_string(plan.kbps - audio) + "&audioBitrate=" + std::to_string(audio);
    }
  }
  return result;
}

int integer(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end()) return 0;
  const auto value = it->is_number_integer() ? it->dump() : text(row, key);
  int result = 0;
  const auto end = value.data() + value.size();
  const auto parsed = std::from_chars(value.data(), end, result);
  return parsed.ec == std::errc() && parsed.ptr == end && result > 0 ? result : 0;
}

const json* decisionMedia(const json& decision, const Attempt& attempt, const std::string& item, Scope scope) {
  const auto& rows = array(decision, "Metadata");
  if (rows.size() != 1 || id(rows.front(), "ratingKey") != item) return nullptr;
  const auto& media = array(rows.front(), "Media");
  const auto& version = attempt.version;
  const json* match = nullptr;
  for (const auto& row : media) {
    if (id(row, "id") != version.id) {
      if (flag(row, "selected")) return nullptr;
      continue;
    }
    if (match || (row.contains("selected") && !flag(row, "selected"))) return nullptr;
    if (row.contains("protocol") && text(row, "protocol") != "hls") return nullptr;
    match = &row;
  }
  if (!match) return nullptr;
  const auto& parts = array(*match, "Part");
  if (parts.size() != version.parts.size()) return nullptr;
  const size_t expected = scope == Scope::Title ? 0 : attempt.part;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (id(parts[i], "id") != version.parts[i].id ||
        (parts[i].contains("selected") && flag(parts[i], "selected") != (i == expected))) return nullptr;
  }
  return match;
}

std::optional<Error> checkAudio(const json* audio, const MovieTvPart& part, const Attempt& attempt,
                                Scope scope, StreamOutput& output) {
  const auto* wanted = scope == Scope::Title ? selected(part, Type::Audio) : attempt.plan.audio;
  if (!audio) {
    if (wanted) return Error{Reason::TrackUnavailable};
    if (!attempt.version.audio.empty()) return Error{attempt.failure()};
    return {};
  }
  const auto sourceId = id(*audio, "id");
  if (sourceId.empty() || (wanted && sourceId != wanted->id) ||
      (audio->contains("selected") && !flag(*audio, "selected"))) return Error{Reason::TrackUnavailable};
  if (!wanted && std::none_of(part.tracks.begin(), part.tracks.end(), [&](const auto& t) {
        return t.type == Type::Audio && t.id == sourceId;
      })) return Error{Reason::TrackUnavailable};
  const auto codec = text(*audio, "codec");
  const auto action = text(*audio, "decision");
  if (codec != "aac" && codec != "ac3") return Error{attempt.failure()};
  if (attempt.limits && integer(*audio, "channels") > attempt.limits->audioChannels)
    return Error{attempt.failure()};
  if (action == "transcode") {
    if (!attempt.encode()) output.mode = StreamMode::AudioConversion;
  } else if (action != "copy" || attempt.plan.convertAudio ||
             (wanted && !wanted->codec.empty() && wanted->codec != codec)) {
    return Error{Reason::TrackUnavailable};
  }
  return {};
}

MovieTvResult<HlsDecision> checkVideo(const json& row, const Attempt& attempt, const MovieTvPart& part) {
  const auto action = text(row, "decision");
  if (action != (attempt.encode() ? "transcode" : "copy")) return Error{attempt.failure()};
  const auto* wanted = selected(part, Type::Video);
  if (!wanted)
    for (const auto& t : part.tracks) {
      if (t.type != Type::Video) continue;
      wanted = &t;
      break;
    }
  if ((wanted && !wanted->id.empty() && id(row, "id") != wanted->id) ||
      (row.contains("selected") && !flag(row, "selected"))) return Error{Reason::InvalidReply};
  Track video;
  video.codec = text(row, "codec");
  video.profile = text(row, "profile");
  video.bitDepth = integer(row, "bitDepth");
  video.fps = number<double>(row, "frameRate");
  video.transfer = text(row, "colorTrc");
  video.dolbyVisionProfile = integer(row, "DOVIProfile");
  if (video.codec != "h264" && video.codec != "hevc") return Error{attempt.failure()};
  if (attempt.encode()) {
    if (video.transfer.empty()) video.transfer = text(row, "colorTransfer");
    if (!video.dolbyVisionProfile) video.dolbyVisionProfile = integer(row, "doviProfile");
    if (row.contains("bitDepth") && !video.bitDepth) return Error{attempt.failure()};
    if (row.contains("frameRate") && !(video.fps > 0)) {
      const auto fps = text(row, "frameRate");
      const auto end = fps.data() + fps.size();
      const auto parsed = std::from_chars(fps.data(), end, video.fps);
      if (parsed.ec != std::errc() || parsed.ptr != end || !(video.fps > 0)) return Error{attempt.failure()};
    }
  }
  const auto& v = attempt.version;
  const int width = integer(row, "width"), height = integer(row, "height");
  if (!width || !height || (attempt.limits && !canPlayVideo(*attempt.limits, video, width, height)))
    return Error{attempt.failure()};
  if (!attempt.encode()) {
    if ((!attempt.codec().empty() && attempt.codec() != "unknown" && video.codec != attempt.codec()) ||
        (v.width && width != v.width) || (v.height && height != v.height) ||
        (attempt.plan.lines && height > attempt.plan.lines)) return Error{attempt.failure()};
    return HlsDecision{{StreamMode::Remux, width, height}, video.codec, 0};
  }
  // canPlayVideo considers every decoder. The decision must also fit
  // the particular route advertised for this codec.
  const auto* route = video.codec == "hevc" ? attempt.hevc : attempt.avc;
  if (!route || width > route->width || height > route->height || video.fps > route->fps ||
      video.bitDepth > targetBits(video.codec)) return Error{attempt.failure()};
  return HlsDecision{{StreamMode::Transcode, width, height}, video.codec, route->fps};
}

MovieTvResult<HlsDecision> verify(const json& reply, const Attempt& attempt, const std::string& item,
                                  const HlsRequest& input) {
  const auto& decision = member(reply, "MediaContainer");
  // directPlayDecisionCode=3000 also accompanies working HLS.
  if (integer(decision, "generalDecisionCode") != 1001 ||
      integer(decision, "mdeDecisionCode") >= 2000 ||
      (decision.contains("transcodeDecisionCode") && integer(decision, "transcodeDecisionCode") != 1001))
    return Error{attempt.failure()};
  const auto scope = input.scope;
  const auto* media = decisionMedia(decision, attempt, item, scope);
  if (!media) return Error{Reason::InvalidReply};
  const auto index = scope == Scope::Title ? 0 : attempt.part;
  const auto& part = array(*media, "Part")[index];
  if (part.contains("container") && text(part, "container") != "mpegts") return Error{attempt.failure()};
  const json *video = nullptr, *audio = nullptr, *burn = nullptr;
  for (const auto& stream : array(part, "Stream")) {
    const auto action = text(stream, "decision");
    if (action == "ignore") continue;
    switch (integer(stream, "streamType")) {
      case 1:
        if (video) return Error{attempt.failure()};
        video = &stream;
        break;
      case 2:
        if (audio) return Error{Reason::TrackUnavailable};
        audio = &stream;
        break;
      case 3:
        if (burn || action != "burn" || !flag(stream, "selected")) return Error{Reason::TrackUnavailable};
        burn = &stream;
        break;
    }
  }
  if (!video) return Error{attempt.failure()};
  if (attempt.burn() != bool(burn) || (burn && id(*burn, "id") != attempt.plan.subtitle->id))
    return Error{Reason::TrackUnavailable};
  const auto& source = attempt.version.parts[index];
  auto checked = checkVideo(*video, attempt, source);
  if (auto* error = std::get_if<Error>(&checked)) return *error;
  auto& result = std::get<HlsDecision>(checked);
  if (auto error = checkAudio(audio, source, attempt, scope, result.output)) return *error;
  if (attempt.plan.kbps) {
    const int picture = integer(*video, "bitrate"), sound = audio ? integer(*audio, "bitrate") : 0;
    const auto rate = int64_t(picture) + sound;
    if (input.hardKbps || attempt.encode()) {
      const int cap = input.hardKbps ? input.hardKbps : attempt.plan.kbps;
      const int total = integer(*media, "bitrate");
      if (!picture || (audio && !sound) || rate > cap || (media->contains("bitrate") && (!total || total > cap)))
        return Error{input.hardKbps ? Reason::RouteLimit : attempt.failure()};
    } else if (rate > attempt.plan.kbps) return Error{attempt.failure()};
  }
  return checked;
}

}  // namespace

MovieTvResult<MovieTvDelivery> negotiate(const MovieTvServer& server, const MovieTvOrigin& origin,
                                         const MovieTvTitle& title, const StreamRequest& request,
                                         const Decodes& decodes, const StreamCleanup& cleanup,
                                         MovieTvBrowse::Cancel cancel) {
  if (cancel) return Error{Reason::Unreachable};
  const auto media = indexOf(title.versions, request.version);
  if (media == title.versions.size()) return Error{Reason::InvalidReply};
  const auto& version = title.versions[media];
  const auto index = indexOf(version.parts, request.part);
  auto file = original(server, origin, title, media, index);
  if (auto* error = std::get_if<Error>(&file)) return *error;
  const auto& part = version.parts[index];
  const int cap = origin.route == MovieTvRoute::Relay ? plexClient().service().abilities.relayKbps : 0;
  if (origin.route == MovieTvRoute::Relay && cap <= 0) return Error{Reason::ModeBlocked};
  auto presets = filePresets(plexClient().presets(server), version, request.selection.quality);
  auto planned = planStream(version, part, request, decodes, cap, presets);
  if (auto* error = std::get_if<Error>(&planned)) return *error;
  Attempt attempt{version, media, index, std::get<StreamPlan>(std::move(planned)), decodes.limits.get()};
  auto& plan = attempt.plan;
  MovieTvDelivery result{std::get<MovieTvFile>(std::move(file)), {}, std::move(plan.qualities)};
  // The same item and version for every part and quality: Plex keeps one position for the title.
  PlaybackReporter::Input watched{title.item.id, version.id, {}, streamPartSpan(version, index)};
  if (plan.route == Route::Original) {
    if (auto error = direct(server, origin, result.file, media, index, part.id, cancel)) {
      if ((request.originalOnly || version.mvc) && error->reason == Reason::NoDirectPlay)
        return Error{Reason::OriginalRequired};
      return *error;
    }
    result.target = std::make_shared<const PlaybackReporter::Input>(std::move(watched));
    return result;
  }
  if (!cleanup) return Error{Reason::Unreachable};
  if (auto error = prepareHls(attempt, request)) return *error;
  if (attempt.encode() && server.presets && server.presets->empty()) return Error{Reason::NoTranscode};
  auto input = hlsRequest(attempt, title.item.id, origin, request);
  if (!origin.resolveIp.empty()) {
    input.tunnel = Tunnel::open(origin);
    if (!input.tunnel) return Error{Reason::RouteUnsupported};
  }
  if (cancel) return Error{Reason::Unreachable};
  // PMS ignores a requested track id on a conversion unless the part
  // selection also changes. Only this case needs a viewer-wide PUT.
  const auto* audio = plan.audio && !plan.audio->selected ? plan.audio : nullptr;
  const auto* subtitle = attempt.burn() && !plan.subtitle->selected ? plan.subtitle : nullptr;
  if (audio || subtitle)
    if (auto error = selectTracks(server, origin, part.id, audio, subtitle, cancel)) return *error;
  if (cancel) return Error{Reason::Unreachable};
  auto reply = plex::request(server, origin, kUniversal + std::string("decision") + input.query,
                             cancel, "Generic", input.headers);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  auto output = verify(std::get<json>(reply), attempt, title.item.id, input);
  if (auto* error = std::get_if<Error>(&output)) return *error;
  auto hls = startHls(server, origin, input, std::get<HlsDecision>(output), version, index, cleanup, cancel);
  if (auto* error = std::get_if<Error>(&hls)) return *error;
  result.hls = std::get<MovieTvDelivery::Hls>(std::move(hls));
  watched.session = input.session;
  result.target = std::make_shared<const PlaybackReporter::Input>(std::move(watched));
  return result;
}

}  // namespace plex
