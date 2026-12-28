// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "jellyfin_client.h"

#include "file_util.h"
#include "jellyfin_request.h"
#include "movietv_subtitles.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using Cancel = SubtitleSearch::Cancel;
using Error = SubtitleSearch::Error;
using Hits = SubtitleSearch::Hits;
using server_json::json;
using server_json::text;

// Alternate cuts are separate items. The search endpoint takes an item
// GUID, not a navigation row plus a MediaSourceId.
bool playingCut(const MovieTvServer& server, const MovieTvPlay& play, const MovieTvPart& part) {
  const auto& id = play.item;
  return server.enabled && server.service == jellyfinClient().service().id && !server.id.empty() &&
         play.server == server.id && !play.offlineOnly && id == play.version && id == part.id &&
         id == part.sourceId && id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos &&
         id.find_first_not_of('0') != id.npos;
}

// Use Jellyfin's three-letter codes for the picker languages, but don't
// collapse an explicit region or script to its parent language.
std::string languageCode(std::string code) {
  if (code.size() < 2 || code.size() > 8) return {};
  code = lowerCase(std::move(code));
  if (code == "en") return "eng";
  if (code == "de" || code == "ger") return "deu";
  if (code == "fr" || code == "fre") return "fra";
  if (code == "es") return "spa";
  if (code == "ja") return "jpn";
  if (code == "pt") return "por";
  if (code == "zh" || code == "chi") return "zho";
  const auto dash = code.find('-');
  if (std::min(dash, code.size()) > 3 || code == "und") return {};
  if (dash != code.npos && (dash < 2 || (code.size() != dash + 3 && code.size() != dash + 5) ||
                            code.find('-', dash + 1) != code.npos)) return {};
  return code.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") == code.npos ? code : std::string{};
}

bool textCodec(const std::string& codec) {
  return codec == "srt" || codec == "subrip" || codec == "ass" || codec == "ssa" ||
         codec == "vtt" || codec == "webvtt";
}

bool safe(const std::string& value, size_t limit) {
  return value.size() <= limit && value.find_first_not_of(' ') != value.npos &&
         value.find_first_of("/\\") == value.npos && validUtf8(value) &&
         std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

// SubtitleManager.Normalize adds the provider digest. Everything after
// the first underscore belongs to the plugin, including more underscores.
bool reference(const std::string& id) {
  return id.size() > 33 && id[32] == '_' && id.find_first_not_of("0123456789abcdef") == 32 && safe(id, 2048);
}

enum class Read { Search, File };

template <size_t limit>
size_t append(char* data, size_t size, size_t count, void* out) {
  auto& bytes = *static_cast<std::string*>(out);
  const size_t n = size * count;
  if (n > limit - bytes.size()) return 0;
  bytes.append(data, n);
  return n;
}

// A provider may charge for a GET. Use a fresh connection and a single
// checked endpoint, with no redirect, address fallback or replay.
SubtitleSearch::Result<std::string> get(const MovieTvServer& server, const MovieTvOrigin& origin,
                                       const std::string& path, Read read, Cancel cancel) {
  auto at = jellyfin::authorizedOrigin(server, origin);
  if (!at || cancel) return Error::Expired;
  at->headers.emplace_back("Cache-Control: no-cache, no-store");
  if (read == Read::Search) at->headers.emplace_back("Accept: application/json");
  std::string bytes;
  const auto write = read == Read::Search ? append<1u << 20> : append<MovieTvSubtitle::textLimit>;
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl ||
      curl_easy_setopt(curl.get(), CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1)) ||
      curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write) ||
      curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &bytes) ||
      curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "") ||
      curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 1500L) ||
      curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 4000L)) return Error::Failed;
  using Clock = std::chrono::steady_clock;
  const auto until = Clock::now() + std::chrono::seconds(4);
  const server_http::Request request{path, {}, [&] { return cancel || Clock::now() >= until; },
                                     server.unverifiedHost, false};
  const auto reply = server_http::perform(curl.get(), {*at}, request);
  if (cancel) return Error::Expired;
  if (reply.status == 401 || reply.status == 403) return Error::Denied;
  if (reply.status == 429) return Error::Quota;
  if (reply.status == 404 || reply.status == 410) return read == Read::File ? Error::Expired : Error::Unavailable;
  if (reply.code != CURLE_OK || reply.elsewhere || reply.status != 200 || Clock::now() >= until ||
      bytes.empty() || (read == Read::Search && bytes.find('\0') != bytes.npos)) return Error::Failed;
  return bytes;
}

SubtitleSearch::Result<Hits> matches(const json& rows, const MovieTvPart& part,
                                     const std::string& language, Cancel cancel) {
  if (cancel) return Error::Expired;
  if (!rows.is_array()) return Error::Failed;
  const auto file = lowerCase(part.name.substr(0, 1024));
  double fps = 0;
  for (const auto& track : part.tracks)
    if (track.type == MovieTvTrack::Type::Video && track.fps > 0) fps = track.fps;

  struct Match {
    SubtitleHit hit;
    std::tuple<bool, bool, bool> score;
  };
  std::vector<Match> found;
  std::set<std::string> seen;
  for (const auto& row : rows) {
    if (cancel) return Error::Expired;
    SubtitleHit hit;
    hit.language = languageCode(text(row, "ThreeLetterISOLanguageName"));
    if (hit.language != language) continue;
    hit.codec = lowerCase(text(row, "Format"));
    hit.reference = text(row, "Id");
    if (!textCodec(hit.codec) || !reference(hit.reference)) continue;
    const auto provider = text(row, "ProviderName");
    const auto name = text(row, "Name");
    if (name != hit.reference && safe(name, 320)) hit.name = name;
    const bool release = !hit.name.empty() && file.find(lowerCase(hit.name)) != file.npos;
    if (provider != hit.reference && safe(provider, 128) && provider != hit.name)
      hit.name = hit.name.empty() ? provider : hit.name + " · " + provider;
    if (hit.name.empty() || !seen.insert(hit.reference).second) continue;
    hit.hashMatch = server_json::flag(row, "IsHashMatch");
    hit.forced = server_json::flag(row, "Forced");
    hit.hearingImpaired = server_json::flag(row, "HearingImpaired");
    const auto rate = server_json::number<double>(row, "FrameRate");
    if (rate > 0 && rate <= 240) hit.fps = rate;
    const auto score = std::make_tuple(hit.hashMatch, release, fps > 0 && std::abs(fps - hit.fps) < .01);
    found.push_back({std::move(hit), score});
  }
  // Jellyfin concatenates plugins. Shortlist across all of them before
  // the binding's 32-row cap, using the release without its provider
  // label. StreamSwitch owns the final display order and pick indices.
  std::stable_sort(found.begin(), found.end(), [](const Match& a, const Match& b) { return a.score > b.score; });
  if (cancel) return Error::Expired;
  Hits hits;
  for (auto& match : found) {
    hits.push_back(std::move(match.hit));
    if (hits.size() == 32) break;
  }
  return hits;
}

}  // namespace

SubtitleSearch::Result<Hits> JellyfinClient::findSubtitles(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvPlay& play,
    const MovieTvPart& part, const std::string& language, Cancel cancel) const {
  if (cancel || !playingCut(server, play, part)) return Error::Expired;
  const auto code = languageCode(language);
  if (code.empty()) return Error::Unavailable;
  auto reply = get(server, origin, "/Items/" + play.item + "/RemoteSearch/Subtitles/" + code, Read::Search, cancel);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  return matches(json::parse(std::get<std::string>(reply), nullptr, false), part, code, cancel);
}

SubtitleSearch::Result<SubtitleFile> JellyfinClient::fetchSubtitle(
    const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvPlay& play,
    const MovieTvPart& part, const SubtitleHit& hit, Cancel cancel) const {
  if (cancel || !playingCut(server, play, part)) return Error::Expired;
  if (!reference(hit.reference) || !textCodec(hit.codec) || !safe(hit.name, 512) ||
      languageCode(hit.language).empty()) return Error::Failed;
  const auto id = jellyfin::encode(hit.reference);
  if (id.empty()) return Error::Failed;
  // The item-scoped POST installs a library track. Only this GET returns
  // temporary bytes for the result selected from the bound search.
  auto reply = get(server, origin, "/Providers/Subtitles/Subtitles/" + id, Read::File, cancel);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  auto track = MovieTvSubtitle::fromText(std::get<std::string>(reply), hit.codec, cancel);
  if (cancel) return Error::Expired;
  if (!track) return Error::Failed;
  return SubtitleFile{track->path(), hit.name, hit.language, false, std::move(track), {}, {}};
}
