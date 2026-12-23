#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_request.h"

#include <algorithm>
#include <cmath>

std::optional<MovieTvError> JellyfinClient::report(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                   const MovieTvPlay& play, const PlaybackReporter::Report& event,
                                                   Cancel cancel) const {
  using Event = PlaybackReporter::Event;
  const auto& input = event.target;
  std::string path = "/Sessions/Playing";
  if (event.event == Event::Progress) path += "/Progress";
  if (event.event == Event::Stop) path += "/Stopped";
  server_json::json body = {{"CanSeek", true}, {"IsPaused", event.paused}, {"PlayMethod", "DirectPlay"}};
  auto position = event.position;
  if (play.offlineOnly) {
    // Only a verified local original has no negotiated input or session.
    if (input || event.departing || server.id.empty() || play.server != server.id ||
        !jellyfin::key(play.item) || play.version != play.item)
      return MovieTvError{MovieTvError::Reason::InvalidReply};
    body["ItemId"] = play.item;
    body["MediaSourceId"] = play.item;
    if (event.duration && !(*event.duration > 0 && *event.duration <= jellyfin::kMaxFileSeconds))
      return MovieTvError{MovieTvError::Reason::InvalidReply};
    if (event.finished) position = event.duration;
    if (position && !(*position >= 0 && *position <= jellyfin::kMaxFileSeconds))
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
  auto reply = jellyfin::request(server, origin, path, cancel, jellyfin::Method::Post, body);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  return {};
}
