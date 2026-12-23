// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_hls.h"

#include "mediabrowser_bridge.h"
#include "mediabrowser_request.h"
#include "stash_http.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string_view>

namespace mediabrowser {
namespace {

using Reason = MovieTvError::Reason;
using View = std::string_view;
using Fields = std::map<std::string, View>;

template <class T>
bool number(View text, T& value) {
  if (text.empty()) return false;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  return parsed.ec == std::errc() && parsed.ptr == end;
}

View take(View& text, char separator) {
  const auto end = text.find(separator);
  const auto part = text.substr(0, end);
  text.remove_prefix(end == text.npos ? text.size() : end + 1);
  return part;
}

View line(View& text) {
  auto row = take(text, '\n');
  if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
  return row;
}

std::string lower(View s) {
  std::string result(s);
  for (auto& c : result)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return result;
}

// Keep the server's actual encoding parameters, including per-segment
// timing, but never its credential. Reject encoded or duplicate names.
bool query(View text, Fields& fields, std::string& path) {
  if (text.empty() || text.back() == '&') return false;
  while (!text.empty()) {
    const auto pair = take(text, '&');
    auto value = pair;
    const auto name = lower(take(value, '='));
    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != name.npos)
      return false;
    if (name.find("token") != name.npos || name.find("auth") != name.npos || name == "pw" ||
        name.find("password") != name.npos || name.find("secret") != name.npos || name == "cookie" ||
        name.find("signature") != name.npos || (name.find("key") != name.npos && name != "breakonnonkeyframes"))
      continue;
    if (pair.find('=') == pair.npos || !fields.emplace(name, value).second) return false;
    path += fields.size() == 1 ? '?' : '&';
    path += pair;
  }
  return true;
}

bool withinRate(Fields& fields, const HlsRequest& input) {
  if (!input.maxKbps) return true;
  int video = 0, audio = 0;
  if (!number(fields["videobitrate"], video) || video <= 0) return false;
  if ((input.audioIndex || fields.count("audiobitrate")) &&
      (!number(fields["audiobitrate"], audio) || audio < 0 || (input.audioIndex && !audio))) return false;
  return int64_t(video) + audio <= int64_t(input.maxKbps) * 1000;
}

// Both playlists carry the offer even when the encoder selects AVC.
// Jellyfin repeats it on segments and can escape the comma for audio copy.
bool matchesOffer(View codecs, const HlsRequest& input) {
  return codecs == input.videoCodecs() ||
         (input.offerHevc && (codecs == "hevc%2Ch264" || codecs == "hevc%2ch264"));
}

struct Session {
  const MovieTvServer& server;
  const HlsRequest& input;
  std::string folder;

  // PlaybackInfo uses an API path even on a sub-path installation.
  // Both playlists use relative names in that same item directory.
  std::string path(View uri, const std::string& name, double start = 0, double length = 0) const {
    if (uri.size() > 8192 || uri.find_first_of("#\\") != uri.npos ||
        std::any_of(uri.begin(), uri.end(), [](unsigned char c) { return c <= 32 || c >= 127; })) return {};
    const auto file = take(uri, '?');
    auto result = folder + name;
    const bool master = name == "master.m3u8";
    if (master ? file != result : file != name) return {};
    Fields fields;
    if (!query(uri, fields, result) || result.find(server.credentials.token) != result.npos ||
        fields["playsessionid"] != input.session) return {};
    // The item, exact sequence number and private session are the entire
    // segment address on a session-scoped playlist.
    const bool scoped = input.protocol == PlaybackProtocol::Emby;
    if (scoped && length > 0) return fields.size() == 1 ? result : std::string{};
    if (fields["deviceid"] != server.credentials.deviceId || fields["mediasourceid"] != input.source ||
        fields["segmentcontainer"] != "ts" ||
        !matchesOffer(fields["videocodec"], input) || !withinRate(fields, input)) return {};
    if (fields.count("subtitlestreamindex") && fields["subtitlestreamindex"] != "-1") return {};
    if (fields.count("starttimeticks") && fields["starttimeticks"] != "0") return {};
    if (length > 0) {
      // Keyframe-aligned copies need not have the requested segment length.
      // Compare against the actual playlist, not index * SegmentLength.
      int64_t first = 0, ticks = 0;
      if (!number(fields["runtimeticks"], first) || !number(fields["actualsegmentlengthticks"], ticks) ||
          first < 0 || ticks <= 0 || std::abs(first / 1e7 - start) > 1 || std::abs(ticks / 1e7 - length) > 1)
        return {};
    }
    if (input.mode == StreamMode::Transcode) {
      if (fields["allowvideostreamcopy"] != "false") return {};
    } else if (fields.count("allowvideostreamcopy") && fields["allowvideostreamcopy"] != "true") return {};
    if (input.audioIndex) {
      if (fields["audiostreamindex"] != std::to_string(*input.audioIndex)) return {};
      const auto codec = fields["audiocodec"];
      if (master || scoped || input.mode == StreamMode::AudioConversion) {
        if (codec != "aac") return {};
      } else if (codec != "copy" && (input.mode == StreamMode::Remux || codec != "aac")) return {};
    } else if (fields.count("audiostreamindex") && fields["audiostreamindex"] != "-1") return {};
    return result;
  }
};

bool selectedVideo(View video, const HlsRequest& input) {
  if (video.substr(0, 5) == "avc1.") {
    if (video.size() != 11 || video.find_first_not_of("0123456789abcdefABCDEF", 5) != video.npos) return false;
    if (input.protocol == PlaybackProtocol::Emby || input.mode != StreamMode::Transcode) return true;
    const auto id = lower(video.substr(5, 2));
    const char* profile = id == "64" ? "high" : id == "4d" ? "main" : id == "42" ? "baseline" : nullptr;
    return profile && input.avcProfiles.find(profile) != std::string::npos;
  }

  // Jellyfin's HEVC Main tag includes a decimal level. The Main 10
  // profile of some source files was not offered for conversion.
  constexpr View main = "hvc1.1.4.L";
  if (!input.offerHevc || video.substr(0, main.size()) != main) return false;
  video.remove_prefix(main.size());
  const auto digits = take(video, '.');
  unsigned level = 0;
  return number(digits, level) && digits.front() != '0' && level <= 255 && video == "B0";
}

bool variant(View attrs, const HlsRequest& input, StreamOutput& out) {
  const bool embyPair = input.protocol == PlaybackProtocol::Emby && input.offerHevc;
  Fields values;
  while (!attrs.empty()) {
    const auto name = take(attrs, '=');
    if (name.empty() || attrs.empty() || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != name.npos ||
        name.find("URI") != name.npos ||
        name == "AUDIO" || name == "SUBTITLES" || name == "VIDEO") return false;
    View value;
    if (attrs.front() == '"') {
      attrs.remove_prefix(1);
      if (attrs.find('"') == attrs.npos) return false;
      value = take(attrs, '"');
      if (!take(attrs, ',').empty()) return false;
    } else {
      if (embyPair && name == "CODECS") return false;
      value = take(attrs, ',');
    }
    if (value.empty() || !values.emplace(name, value).second) return false;
  }
  auto size = values["RESOLUTION"];
  int64_t rate = 0, peak = 0;
  // Some masters include both the budget and the higher peak estimate.
  // Check the actual encoder allocation (withinRate) and its average.
  if (!number(values["BANDWIDTH"], peak) || peak <= 0) return false;
  rate = peak;
  if (input.protocol == PlaybackProtocol::Emby &&
      (!number(values["AVERAGE-BANDWIDTH"], rate) || rate <= 0 || rate > peak)) return false;
  if (!number(take(size, 'x'), out.width) || !number(size, out.height) ||
      out.width <= 0 || out.height <= 0 || out.width > input.maxWidth || out.height > input.maxHeight ||
      (input.maxKbps && rate > int64_t(input.maxKbps) * 1000)) return false;
  if (input.mode != StreamMode::Transcode &&
      (out.width != input.maxWidth || out.height != input.maxHeight)) return false;
  // Emby 4.10 can omit CODECS for HEVC. The player still requires selected video.
  const auto declared = values.find("CODECS");
  if (declared == values.end()) return embyPair;
  auto codecs = declared->second;
  const auto video = input.audioIndex ? take(codecs, ',') : codecs;
  return selectedVideo(video, input) && (!input.audioIndex || codecs == "mp4a.40.2");
}

std::string child(View text, const Session& session, StreamOutput& out) {
  if (line(text) != "#EXTM3U") return {};
  bool stream = false;
  std::string path;
  while (!text.empty()) {
    const auto row = line(text);
    if (row.empty()) continue;
    if (!stream && session.input.protocol == PlaybackProtocol::Emby &&
        (row == "#EXT-X-VERSION:3" || row == "#EXT-X-INDEPENDENT-SEGMENTS")) continue;
    // Indexed titles append Trickplay descriptors after the video URI.
    // The preview reader uses its own verified index. Ignore the whole
    // descriptor here, never resolving its URI or accepting a second path.
    constexpr View image = "#EXT-X-IMAGE-STREAM-INF:";
    if (!path.empty() && row.substr(0, image.size()) == image && row.size() > image.size() &&
        row.find_first_of("\r\0", 0, 2) == row.npos) continue;
    constexpr View tag = "#EXT-X-STREAM-INF:";
    if (row.substr(0, tag.size()) == tag) {
      if (stream || !variant(row.substr(tag.size()), session.input, out)) return {};
      stream = true;
    } else {
      if (!stream || !path.empty()) return {};
      path = session.path(row, "main.m3u8");
      if (path.empty()) return {};
    }
  }
  return path;
}

// Generate the player playlist from numbers, never by forwarding arbitrary
// tags, titles, query strings or paths supplied by the server.
bool playlist(View text, const Session& session, Vod& vod) {
  if (line(text) != "#EXTM3U") return false;
  bool type = false, sequence = false, end = false;
  int target = 0, version = 0;
  double duration = 0, pending = 0;
  vod.playlist = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-PLAYLIST-TYPE:VOD\n#EXT-X-MEDIA-SEQUENCE:0\n";
  while (!text.empty()) {
    auto row = line(text);
    if (row.empty()) continue;
    if (end) return false;
    if (row.front() != '#') {
      if (!pending || vod.segments.size() >= 16384) return false;
      const auto file = std::to_string(vod.segments.size()) + ".ts";
      auto path = session.path(row, "hls1/main/" + file, duration, pending);
      if (path.empty()) return false;
      vod.segments.push_back(std::move(path));
      vod.playlist += file + "\n";
      duration += pending;
      pending = 0;
    } else if (row == "#EXT-X-ENDLIST") {
      if (pending) return false;
      end = true;
    } else {
      const auto tag = take(row, ':');
      if (tag == "#EXTINF") {
        // Jellyfin may put a title such as " nodesc" after the comma.
        // Only the duration belongs in the generated playlist.
        const auto seconds = take(row, ',');
        if (!type || !sequence || !target || pending ||
            seconds.find_first_not_of("0123456789.") != seconds.npos || seconds.size() > 24 ||
            !number(seconds, pending) || !(pending > 0 && pending <= target + .5)) return false;
        // Emby gives even a fractional tail the full segment duration.
        // Keep its last samples, but end the timeline at the file runtime.
        if (session.input.protocol == PlaybackProtocol::Emby && duration + pending > session.input.duration) {
          pending = session.input.duration - duration;
          if (pending <= 0) return false;
          char tail[32];
          const auto length = std::to_chars(tail, tail + sizeof(tail), pending, std::chars_format::fixed, 7);
          if (length.ec != std::errc()) return false;
          vod.playlist += "#EXTINF:" + std::string(tail, length.ptr) + ",\n";
        } else {
          vod.playlist += "#EXTINF:" + std::string(seconds) + ",\n";
        }
      } else if (!vod.segments.empty() || pending) return false;
      else if (tag == "#EXT-X-PLAYLIST-TYPE" && !type && row == "VOD") type = true;
      else if (tag == "#EXT-X-MEDIA-SEQUENCE" && !sequence && row == "0") sequence = true;
      else if (tag == "#EXT-X-VERSION" && !version) {
        if (!number(row, version) || version <= 0) return false;
      } else if (tag == "#EXT-X-TARGETDURATION" && !target) {
        if (!number(row, target) || target <= 0 || target > 120) return false;
        vod.playlist += "#EXT-X-TARGETDURATION:" + std::to_string(target) + "\n";
      } else return false;
    }
  }
  vod.playlist += "#EXT-X-ENDLIST\n";
  return end && !vod.segments.empty() && std::abs(duration - session.input.duration) <= 1;
}

MovieTvResult<std::string> fetch(const server_http::Candidate& at, const std::string& host,
                                 const std::string& path, MovieTvBrowse::Cancel cancel) {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl || cancel) return MovieTvError{Reason::Unreachable};
  std::string body;
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, stashAppend<8 * 1024 * 1024>);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 3500L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 8000L);
  const auto r = server_http::perform(curl.get(), {at}, {path, {}, [&] { return cancel.load(); }, host, false});
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (r.code == CURLE_PEER_FAILED_VERIFICATION || r.code == CURLE_SSL_ISSUER_ERROR)
    return MovieTvError{Reason::Certificate, server_http::host(at.base)};
  if (r.status == 401) return MovieTvError{Reason::Refused};
  if (r.status == 403) return MovieTvError{Reason::PlaybackDenied};
  if (r.code == CURLE_WRITE_ERROR || (r.status >= 300 && r.status < 400))
    return MovieTvError{Reason::InvalidReply};
  if (r.code != CURLE_OK || r.status != 200) return MovieTvError{Reason::Unreachable};
  return body;
}

}  // namespace

MovieTvResult<MovieTvDelivery::Hls> startHls(
    const MovieTvServer& server, const server_http::Candidate& at,
    const HlsRequest& input, const StreamCleanup& cleanup,
    MovieTvBrowse::Cancel cancel) {
  if (cancel || !cleanup) return MovieTvError{Reason::Unreachable};
  if (!identifier(input.item) || !identifier(input.source) || !identifier(input.session) ||
      input.duration <= 0 || !std::isfinite(input.duration) || input.maxKbps < 0 ||
      input.maxWidth <= 0 || input.maxHeight <= 0 || input.mode == StreamMode::DirectPlay ||
      (input.offerHevc && input.mode != StreamMode::Transcode) ||
      (input.audioIndex && *input.audioIndex < 0)) return MovieTvError{Reason::InvalidReply};

  // A player-side HTTP proxy could receive the private loopback URL.
  for (const char* name : {"http_proxy", "HTTP_PROXY", "all_proxy", "ALL_PROXY"})
    if (const char* proxy = std::getenv(name); proxy && *proxy) return MovieTvError{Reason::RouteUnsupported};

  std::string item = input.item;
  if (item.size() == 32 && item.find_first_not_of("0123456789abcdefABCDEF") == item.npos &&
      input.master.rfind("/videos/" + item + "/", 0) != 0)
    for (auto pos : {20, 16, 12, 8}) item.insert(pos, "-");
  const Session session{server, input, "/videos/" + item + "/"};
  const auto master = session.path(input.master, "master.m3u8");
  if (master.empty()) return MovieTvError{Reason::InvalidReply};
  const auto stop = "/Videos/ActiveEncodings?deviceId=" + server.credentials.deviceId +
                    "&playSessionId=" + input.session;
  return prepareBridge(at, server.unverifiedHost, stop, cleanup, cancel,
      [&](const server_http::Candidate& at, Vod& vod) -> MovieTvResult<StreamOutput> {
        auto reply = fetch(at, server.unverifiedHost, master, cancel);
        if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
        StreamOutput out{input.mode};
        const auto path = child(std::get<std::string>(reply), session, out);
        if (path.empty()) return MovieTvError{Reason::InvalidReply};
        reply = fetch(at, server.unverifiedHost, path, cancel);
        if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
        if (!playlist(std::get<std::string>(reply), session, vod)) return MovieTvError{Reason::InvalidReply};
        return out;
      });
}

}  // namespace mediabrowser
