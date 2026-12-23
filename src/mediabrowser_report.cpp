// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"
#include "emby_request.h"
#include "jellyfin_client.h"

#include "mediabrowser_items.h"
#include "jellyfin_request.h"

#include <algorithm>
#include <cmath>

namespace {

std::optional<MovieTvError> sendReport(const mediabrowser::Http& http, const MovieTvServer& server,
                                       const MovieTvOrigin& origin, const MovieTvPlay& play,
                                       const PlaybackReporter::Report& event, MovieTvBrowse::Cancel cancel,
                                       server_json::json body) {
  using Event = PlaybackReporter::Event;
  const auto& input = event.target;
  std::string path = "/Sessions/Playing";
  if (event.event == Event::Progress) path += "/Progress";
  if (event.event == Event::Stop) path += "/Stopped";
  body["CanSeek"] = true;
  body["IsPaused"] = event.paused;
  body["PlayMethod"] = "DirectPlay";
  auto position = event.position;
  if (play.offlineOnly) {
    // Only a verified local original has no negotiated input.
    if (input || event.departing || server.id.empty() || play.server != server.id ||
        !mediabrowser::key(play.item) || !mediabrowser::key(play.version))
      return MovieTvError{MovieTvError::Reason::InvalidReply};
    body["ItemId"] = play.item;
    body["MediaSourceId"] = play.version;
    if (event.duration && !(*event.duration > 0 && *event.duration <= mediabrowser::kMaxFileSeconds))
      return MovieTvError{MovieTvError::Reason::InvalidReply};
    if (event.finished) position = event.duration;
    if (position && !(*position >= 0 && *position <= mediabrowser::kMaxFileSeconds))
      return MovieTvError{MovieTvError::Reason::InvalidReply};
    if (position && event.duration) position = std::min(*position, *event.duration);
  } else {
    if (!input || input->session.empty()) return MovieTvError{MovieTvError::Reason::InvalidReply};
    body["ItemId"] = input->item;
    body["MediaSourceId"] = input->source;
    body["PlaySessionId"] = input->session;
    static_assert(StreamMode{} == StreamMode::DirectPlay);
    switch (input->mode) {
      case StreamMode::DirectPlay: break;
      case StreamMode::Remux:
      case StreamMode::AudioConversion: body["PlayMethod"] = "DirectStream"; break;
      case StreamMode::Transcode: body["PlayMethod"] = "Transcode"; break;
    }
    const auto span = input->span;
    if (event.finished) position = span.end;
    if (position) position = std::clamp(*position, span.begin, span.end) - span.begin;
  }
  if (position) {
    body["PositionTicks"] = std::llround(*position * 10000000);
  } else if (event.event == Event::Stop) {
    // Close the session without claiming completion or a rewind to zero.
    body["Failed"] = true;
  }
  auto reply = http(server, origin, path, cancel, mediabrowser::Method::Post, body);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  return {};
}

}  // namespace

std::optional<MovieTvError> JellyfinClient::report(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                   const MovieTvPlay& play, const PlaybackReporter::Report& event,
                                                   Cancel cancel) const {
  if (play.offlineOnly && play.version != play.item) return MovieTvError{MovieTvError::Reason::InvalidReply};
  return sendReport(jellyfin::request, server, origin, play, event, cancel, {});
}

std::optional<MovieTvError> EmbyClient::report(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const MovieTvPlay& play, const PlaybackReporter::Report& event,
                                               Cancel cancel) const {
  server_json::json body;
  // Emby requires a session even for a connected local copy. The saved
  // device id is unique to this login and never denotes an encoder.
  if (play.offlineOnly) body["PlaySessionId"] = server.credentials.deviceId;
  if (event.event == PlaybackReporter::Event::Progress)
    body["EventName"] = event.paused ? "Pause" : "TimeUpdate";
  return sendReport(emby::request, server, origin, play, event, cancel, std::move(body));
}
