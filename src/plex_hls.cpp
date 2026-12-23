// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_hls.h"

#include "plex_request.h"
#include "plex_tunnel.h"

#include <charconv>
#include <cmath>
#include <sstream>
#include <string_view>

namespace plex {
namespace {

using Hls = MovieTvDelivery::Hls;
using Error = MovieTvError;
using Reason = Error::Reason;

// Accept the same-origin absolute, root-relative or relative spelling of
// a path inside this session. Never forward account headers to the player.
std::string sessionPath(std::string line, const std::string& base, const std::string& folder,
                        const std::string& root) {
  const auto sub = base.find('/', base.find("://") + 3);
  if (line.rfind(base + "/", 0) == 0) line.erase(0, base.size());
  else if (sub != base.npos && line.rfind(base.substr(sub) + "/", 0) == 0) line.erase(0, sub);
  if (line.empty()) return {};
  if (line.front() != '/') line = folder + line;
  if (line.rfind(root, 0) != 0 || line.size() > 2048 || line.find("..") != line.npos ||
      line.find("//") != line.npos || line.find("/.") != line.npos ||
      line.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_-.", root.size())
          != line.npos)
    return {};
  return line;
}

bool dimensions(std::string_view size, const StreamOutput& output) {
  const auto matches = [&](int w, int h) {
    return w > 0 && h > 0 && size == std::to_string(w) + "x" + std::to_string(h);
  };
  if (matches(output.width, output.height)) return true;
  // PMS can round one scaled dimension down by an even pair between
  // decision and start (720x404 became 718x404). Never exceed the decision.
  return output.mode == StreamMode::Transcode &&
         (matches(output.width - 2, output.height) || matches(output.width, output.height - 2));
}

// The TS master can omit CODECS. When present it must describe the
// decision, not just one of the codecs in the original offer.
bool matchesCodecs(std::string_view list, const std::string& video) {
  bool found = false;
  for (;;) {
    const auto end = list.find(',');
    const auto codec = list.substr(0, end);
    const auto name = codec.substr(0, codec.find('.'));
    if (name != "mp4a" && name != "ac-3") {
      const bool hevc = name == "hvc1" || name == "hev1";
      const bool avc = name == "avc1" || name == "avc3";
      if (found || (video == "hevc" ? !hevc : !avc)) return false;
      found = true;
    }
    if (end == list.npos) return found;
    list.remove_prefix(end + 1);
  }
}

std::optional<Error> checkVariant(std::string_view line, const HlsDecision& decision, int hardKbps) {
  line.remove_prefix(line.find(':') + 1);
  const bool encoded = decision.output.mode == StreamMode::Transcode;
  bool resolution = false, codecs = false, frameRate = false, bandwidth = false;
  while (!line.empty()) {
    const auto key = line.find_first_of("=,");
    if (!key || key == line.npos || line[key] != '=') return Error{Reason::InvalidReply};
    const auto name = line.substr(0, key);
    line.remove_prefix(key + 1);
    const bool quoted = !line.empty() && line.front() == '"';
    if (quoted) line.remove_prefix(1);
    const auto end = line.find(quoted ? '"' : ',');
    if (quoted && end == line.npos) return Error{Reason::InvalidReply};
    const auto value = line.substr(0, end);
    const auto finish = value.data() + value.size();
    if (name == "RESOLUTION") {
      if (resolution || quoted || !dimensions(value, decision.output)) return Error{Reason::InvalidReply};
      resolution = true;
    } else if (encoded && name == "CODECS") {
      if (codecs || !quoted || !matchesCodecs(value, decision.videoCodec)) return Error{Reason::InvalidReply};
      codecs = true;
    } else if (encoded && name == "FRAME-RATE") {
      double fps = 0;
      const auto parsed = std::from_chars(value.data(), finish, fps);
      if (frameRate || parsed.ec != std::errc() || parsed.ptr != finish || !(fps > 0 && fps <= decision.maxFps))
        return Error{Reason::InvalidReply};
      frameRate = true;
    } else if (hardKbps && name == "BANDWIDTH") {
      // The peak rate covers the whole variant. AVERAGE-BANDWIDTH isn't a substitute.
      int64_t rate = 0;
      const auto parsed = std::from_chars(value.data(), finish, rate);
      if (bandwidth || quoted || parsed.ec != std::errc() || parsed.ptr != finish ||
          rate <= 0 || rate > int64_t(hardKbps) * 1000) return Error{Reason::RouteLimit};
      bandwidth = true;
    }
    line.remove_prefix(value.size());
    if (quoted) line.remove_prefix(1);
    if (line.empty()) break;
    if (line.front() != ',') return Error{Reason::InvalidReply};
    line.remove_prefix(1);
  }
  if (hardKbps && !bandwidth) return Error{Reason::RouteLimit};
  if (encoded && !resolution && !codecs) return Error{Reason::InvalidReply};
  return {};
}

MovieTvResult<std::string> childPath(const std::string& body, const std::string& address, const std::string& root,
                                      const HlsDecision& decision, int hardKbps) {
  if (body.rfind("#EXTM3U", 0) != 0) return Error{Reason::InvalidReply};
  std::istringstream rows(body);
  std::string line, child;
  bool stream = false;
  while (std::getline(rows, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (line.rfind("#EXT-X-STREAM-INF:", 0) == 0) {
      if (stream) return Error{Reason::InvalidReply};
      if (auto error = checkVariant(line, decision, hardKbps)) return *error;
      stream = true;
    } else if (line.front() != '#') {
      if (!stream || !child.empty()) return Error{Reason::InvalidReply};
      child = sessionPath(line, address, kUniversal, root);
      if (child.size() < 6 || child.compare(child.size() - 5, 5, ".m3u8") != 0) return Error{Reason::InvalidReply};
    }
  }
  return child;
}

size_t append(char* data, size_t size, size_t count, void* to) {
  auto& body = *static_cast<std::string*>(to);
  const size_t bytes = size * count;
  if (bytes > 2 * 1024 * 1024 - body.size()) return 0;
  body.append(data, bytes);
  return bytes;
}

// Check the same input the native reader will open. No token, client
// identity, cookies or certificate exception, including on redirects.
MovieTvResult<std::string> playlist(const MovieTvOrigin& origin, const std::string& path,
                                    MovieTvBrowse::Cancel cancel) {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl) return Error{Reason::Unreachable};
  std::string body;
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, append);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 3500L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 8000L);
  const server_http::Request request{path, [&] { body.clear(); }, [&] { return cancel.load(); }};
  const auto reply = server_http::perform(curl.get(), {{origin.base, {}, origin.resolveIp}}, request);
  if (reply.code == CURLE_PEER_FAILED_VERIFICATION || reply.code == CURLE_SSL_ISSUER_ERROR)
    return Error{Reason::Certificate, server_http::host(origin.base)};
  if (reply.status == 402 || reply.status == 403) return Error{Reason::PlaybackDenied};
  if (reply.code != CURLE_OK || reply.elsewhere || reply.status != 200) return Error{Reason::Unreachable};
  return body;
}

double vodLength(const std::string& body, const std::string& address, const std::string& child,
                 const std::string& root) {
  if (body.rfind("#EXTM3U", 0) != 0) return 0;
  const auto folder = child.substr(0, child.rfind('/') + 1);
  std::istringstream rows(body);
  std::string line;
  double duration = 0, segment = 0;
  bool ended = false;
  while (std::getline(rows, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (line.rfind("#EXTINF:", 0) == 0) {
      if (segment || ended) return 0;
      const auto end = line.data() + line.size();
      const auto number = std::from_chars(line.data() + 8, end, segment);
      if (number.ec != std::errc() || (number.ptr != end && *number.ptr != ',') ||
          !(segment > 0 && std::isfinite(segment))) return 0;
    } else if (line == "#EXT-X-ENDLIST") {
      if (segment) return 0;
      ended = true;
    } else if (line.front() != '#') {
      if (!segment || sessionPath(line, address, folder, root).empty()) return 0;
      duration += segment;
      segment = 0;
    } else if (line.find("URI=") != line.npos) {
      return 0;  // no separate renditions, keys or init files in this TS profile
    }
  }
  return ended ? duration : 0;
}

bool covers(double length, const MovieTvVersion& version, size_t index, Hls::Scope scope) {
  if (!(length > 0 && std::isfinite(length))) return false;
  if (version.parts.size() == 1) {
    const double duration = version.duration > 0 ? version.duration : version.parts.front().duration;
    return !duration || std::abs(length - duration) <= 1;
  }
  double total = 0;
  for (const auto& part : version.parts) total += part.duration;
  // A VOD playlist rounds the last segment to seconds. Reject ambiguous
  // coverage instead of treating a single part as the whole title.
  if (scope == Hls::Scope::Part)
    return std::abs(length - version.parts[index].duration) <= 1 && std::abs(length - total) > 1;
  for (const auto& part : version.parts)
    if (std::abs(length - part.duration) <= 1) return false;
  return std::abs(length - total) <= 1;
}

// The stop queue can be busy with an earlier session. Wake this listener
// immediately, then let the queued callback join its worker before stop.
struct Input {
  StreamLease stop;
  std::shared_ptr<Tunnel> tunnel;
  ~Input() { tunnel->cancel(); }
};

}  // namespace

MovieTvResult<MovieTvDelivery::Hls> startHls(const MovieTvServer& server, const MovieTvOrigin& origin,
                                             const HlsRequest& input, const HlsDecision& decision,
                                             const MovieTvVersion& version, size_t part,
                                             const StreamCleanup& cleanup, MovieTvBrowse::Cancel cancel) {
  if (!cleanup || cancel) return Error{Reason::Unreachable};
  const auto uncertain = std::make_shared<std::atomic<bool>>(true);
  auto lease = cleanup([server, origin, session = input.session, uncertain,
                        tunnel = input.tunnel](MovieTvBrowse::Cancel stopping) {
    if (tunnel) tunnel->finish();
    stop(server, origin, session, *uncertain, stopping);
  });
  if (!lease) return Error{Reason::Unreachable};
  if (input.tunnel) lease = StreamLease(new Input{std::move(lease), input.tunnel});
  if (cancel) return Error{Reason::Unreachable};
  auto reply = master(server, origin, kUniversal + std::string("start.m3u8") + input.query, input.headers, cancel);
  const auto failure = decision.output.mode == StreamMode::Transcode ? Reason::NoTranscode : Reason::VideoCopyFailed;
  if (auto* error = std::get_if<Error>(&reply)) {
    if (error->reason == Reason::Refused || error->reason == Reason::PlaybackDenied) *uncertain = false;
    if (error->reason == Reason::Unreachable && !cancel) return Error{failure};
    return *error;
  }
  *uncertain = false;
  if (cancel) return Error{Reason::Unreachable};
  const auto root = kUniversal + std::string("session/") + input.session + "/";
  auto path = childPath(std::get<std::string>(reply), origin.base, root, decision, input.hardKbps);
  if (auto* error = std::get_if<Error>(&path)) return *error;
  const auto& child = std::get<std::string>(path);
  if (child.empty() || child.find(server.credentials.token) != child.npos) return Error{Reason::InvalidReply};
  auto vod = playlist(origin, child, cancel);
  if (auto* error = std::get_if<Error>(&vod)) return *error;
  const double length = vodLength(std::get<std::string>(vod), origin.base, child, root);
  if (!covers(length, version, part, input.scope)) return Error{failure};
  if (cancel) return Error{Reason::Unreachable};
  return Hls{origin.base + child, decision.output, std::move(lease), input.scope,
             input.tunnel ? input.tunnel->port() : uint16_t{}};
}

}  // namespace plex
