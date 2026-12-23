// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"
#include "emby_login.h"
#include "jellyfin_client.h"

#include "jellyfin_request.h"
#include "mediabrowser_items.h"
#include "mediabrowser_profile.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace {

using namespace server_json;
using Reason = MovieTvError::Reason;
using mediabrowser::PlaybackProfile;
using mediabrowser::PlaybackProtocol;
using Cancel = MovieTvBrowse::Cancel;

// A playable item can still have conversion disabled. PlaybackInfo may
// return a conversion URL even after a permission was withdrawn.
std::optional<MovieTvError> permission(const json& policy, const PlaybackProfile& profile) {
  if (!flag(policy, "EnableMediaPlayback")) return MovieTvError{Reason::PlaybackDenied};
  const bool encode = profile.hls->mode == StreamMode::Transcode;
  if (!flag(policy, encode ? "EnableVideoPlaybackTranscoding" : "EnablePlaybackRemuxing") ||
      (profile.convertAudio && !flag(policy, "EnableAudioPlaybackTranscoding")))
    return MovieTvError{Reason::NoTranscode};
  return {};
}

bool selected(const json& source, const json& body, const std::string& type) {
  const auto field = type + "StreamIndex";
  const auto wanted = body.find(field);
  const auto actual = source.find("Default" + field);
  const bool off = wanted == body.end() || *wanted == -1;
  if (actual == source.end() || actual->is_null()) return off;
  if (!actual->is_number_integer()) return false;
  if (off) return *actual == -1;
  if (*actual != *wanted) return false;
  if (!source.contains("MediaStreams")) return true;
  const auto& tracks = array(source, "MediaStreams");
  return std::count_if(tracks.begin(), tracks.end(), [&](const auto& track) {
    const auto i = track.find("Index");
    return i != track.end() && i->is_number_integer() && *i == *wanted && text(track, "Type") == type;
  }) == 1;
}

std::optional<MovieTvError> verify(const json& data, const MovieTvPart& part, PlaybackProfile& profile,
                                   const std::string& session, bool originalOnly, PlaybackProtocol protocol) {
  if (auto code = data.find("ErrorCode"); code != data.end() && !code->is_null() && *code != "None") {
    if (*code == "NotAllowed") return MovieTvError{Reason::PlaybackDenied};
    return MovieTvError{Reason::InvalidReply};
  }
  const auto& sources = array(data, "MediaSources");
  if (!mediabrowser::key(session) || sources.size() != 1 || text(sources.front(), "Id") != part.sourceId)
    return MovieTvError{Reason::InvalidReply};
  const auto& source = sources.front();
  if ((protocol == PlaybackProtocol::Emby || source.contains("ItemId")) && text(source, "ItemId") != part.id)
    return MovieTvError{Reason::InvalidReply};
  if (!selected(source, profile.body, "Audio") || !selected(source, profile.body, "Subtitle"))
    return MovieTvError{Reason::TrackUnavailable};
  const auto supported = source.find(profile.hls ? "SupportsTranscoding" : "SupportsDirectPlay");
  if (supported == source.end() || !supported->is_boolean()) return MovieTvError{Reason::InvalidReply};
  if (originalOnly || text(source, "Video3DFormat") == "MVC") {
    if (profile.hls || !supported->get<bool>()) return MovieTvError{Reason::OriginalRequired};
    profile.qualities = {StreamQuality::Original};
  }
  if (!profile.hls) {
    if (!supported->get<bool>()) return MovieTvError{Reason::NoDirectPlay};
    return {};
  }
  auto& input = *profile.hls;
  const auto url = source.find("TranscodingUrl");
  if (!supported->get<bool>()) {
    if (url != source.end() && !url->is_null() && *url != "") return MovieTvError{Reason::InvalidReply};
    return MovieTvError{input.mode == StreamMode::Transcode ? Reason::NoTranscode : Reason::VideoCopyFailed};
  }
  if (source.contains("MediaStreams")) {
    const auto& tracks = array(source, "MediaStreams");
    if (std::none_of(tracks.begin(), tracks.end(), [](const auto& track) {
          return text(track, "Type") == "Video" && !flag(track, "IsExternal");
        })) return MovieTvError{Reason::InvalidReply};
  }
  input.session = session;
  input.master = text(source, "TranscodingUrl");
  if (input.master.empty()) return MovieTvError{Reason::InvalidReply};
  // Some restricted accounts get a progressive stream instead of HLS.
  const auto path = std::string_view(input.master).substr(0, input.master.find('?'));
  if (path.substr(path.rfind('/') + 1) == "stream") return MovieTvError{Reason::NoTranscode};
  return {};
}

struct Playback {
  const mediabrowser::Http& http;
  PlaybackProtocol protocol;
  StreamPresets presets;
  const json* policy = nullptr;
  int connectionKbps = 0;
};

MovieTvResult<MovieTvDelivery> deliver(Playback playback,
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title, const StreamRequest& request,
    const Decodes& decodes, const StreamCleanup& cleanup, Cancel cancel) {
  if (cancel) return MovieTvError{Reason::Unreachable};
  const auto* version = title.version(request.version);
  if (!version || version->parts.empty() || version->id != request.version) return MovieTvError{Reason::NoVersions};
  const auto* item = title.playItem(*version);
  if (!item || item->id != version->parts.front().id || version->id != version->parts.front().sourceId)
    return MovieTvError{Reason::InvalidReply};
  if (!item->playbackAllowed) return MovieTvError{Reason::PlaybackDenied};
  const auto i = streamPart(*version, request.position);
  const auto& part = version->parts[i];
  const auto span = streamPartSpan(*version, i);
  if (part.id != request.part || !mediabrowser::key(part.id) || !mediabrowser::key(part.sourceId) ||
      !(span.end > span.begin) || !std::isfinite(span.end) ||
      !std::isfinite(request.position) || request.position < span.begin || request.position > span.end)
    return MovieTvError{Reason::InvalidReply};

  auto at = playback.http.authorizedOrigin(server, origin);
  if (!at) return MovieTvError{Reason::InvalidAddress};
  auto planned = mediabrowser::playbackProfile(part, version->mvc, request, decodes, request.position - span.begin,
                                               std::move(playback.presets), playback.protocol, playback.connectionKbps);
  if (auto* error = std::get_if<MovieTvError>(&planned)) return *error;
  auto& profile = std::get<PlaybackProfile>(planned);
  if (profile.hls) {
    if (!cleanup) return MovieTvError{Reason::Unreachable};
    if (playback.policy) {
      if (auto error = permission(*playback.policy, profile)) return *error;
    } else {
      auto reply = playback.http(server, origin, "/Users/Me", cancel);
      if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
      const auto& user = std::get<json>(reply);
      if (text(user, "ServerId") != server.machineId) return MovieTvError{Reason::WrongServer};
      if (text(user, "Id") != server.credentials.userId) return MovieTvError{Reason::InvalidReply};
      if (auto error = permission(member(user, "Policy"), profile)) return *error;
    }
    if (cancel) return MovieTvError{Reason::Unreachable};
  }
  if (playback.protocol == PlaybackProtocol::Emby) {
    profile.body["UserId"] = server.credentials.userId;
    profile.body["IsPlayback"] = true;
  }
  auto reply = playback.http(server, origin, "/Items/" + part.id + "/PlaybackInfo", cancel,
                             mediabrowser::Method::Post, profile.body);
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& data = std::get<json>(reply);
  const auto session = text(data, "PlaySessionId");
  if (auto error = verify(data, part, profile, session, request.originalOnly || version->mvc, playback.protocol))
    return *error;

  MovieTvDelivery result;
  result.file = {server.id, title.item.id, version->id, part.name, std::move(*at),
                 "/Videos/" + part.id + "/stream?static=true&MediaSourceId=" + part.sourceId,
                 server.unverifiedHost};
  result.qualities = std::move(profile.qualities);
  result.connectionKbps = playback.connectionKbps;
  if (profile.hls) {
    auto prepared = mediabrowser::startHls(server, result.file.at, *profile.hls, cleanup, cancel);
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (auto* error = std::get_if<MovieTvError>(&prepared)) return *error;
    result.hls = std::get<MovieTvDelivery::Hls>(std::move(prepared));
  }
  result.target = std::make_shared<const PlaybackReporter::Input>(
      PlaybackReporter::Input{part.id, part.sourceId, session, span,
                              result.hls ? result.hls->output.mode : StreamMode::DirectPlay});
  return result;
}

}  // namespace

MovieTvResult<MovieTvDelivery> JellyfinClient::negotiate(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title, const StreamRequest& request,
    const Decodes& decodes, const StreamCleanup& cleanup, Cancel cancel) const {
  return deliver({jellyfin::request, PlaybackProtocol::Jellyfin, presets(server)},
                 server, origin, title, request, decodes, cleanup, cancel);
}

MovieTvResult<MovieTvDelivery> EmbyClient::negotiate(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title, const StreamRequest& request,
    const Decodes& decodes, const StreamCleanup& cleanup, Cancel cancel) const {
  // Emby advertises Direct Play even for viewers denied playback. It can
  // also offer a video copy in response to a forbidden encode.
  auto reply = emby::viewerPolicy(server, origin, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& policy = std::get<json>(reply);
  if (!flag(policy, "EnableMediaPlayback")) return MovieTvError{Reason::PlaybackDenied};
  int limit = 0;
  if (origin.route == MovieTvRoute::Remote && policy.contains("RemoteClientBitrateLimit")) {
    const auto& value = policy.at("RemoteClientBitrateLimit");
    if (!value.is_number_integer() || value < 0 || value > INT32_MAX) return MovieTvError{Reason::InvalidReply};
    limit = value.get<int>();
    if (limit > 0 && limit < 1000) return MovieTvError{Reason::RouteLimit};
  }
  auto choices = flag(policy, "EnableVideoPlaybackTranscoding") ? presets(server) : StreamPresets{};
  return deliver({emby::request, PlaybackProtocol::Emby, std::move(choices), &policy, limit / 1000},
                 server, origin, title, request, decodes, cleanup, cancel);
}
