// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "opensubtitles.h"

#include "file_util.h"
#include "movietv_subtitles.h"
#include "server_http.h"
#include "server_json.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Cancel = SubtitleSearch::Cancel;
using Error = SubtitleSearch::Error;
using Hits = SubtitleSearch::Hits;
using server_json::json;
using server_json::text;

// Only a registered build may supply this. Never use a viewer or server key.
constexpr std::string_view kConsumer{};
constexpr size_t kPageLimit = 1u << 20;
// Bound untrusted timestamps before converting seconds to clock ticks.
constexpr std::chrono::seconds kMaxWait = 24h * 365;

uint64_t decimal(std::string_view s) {
  if (s.empty()) return 0;
  uint64_t n = 0;
  const auto end = s.data() + s.size();
  const auto parsed = std::from_chars(s.data(), end, n);
  return parsed.ec == std::errc{} && parsed.ptr == end ? n : 0;
}

// Retry-After can be a delay or an HTTP date. RateLimit-Reset is a
// delay, but some gateways send a Unix timestamp instead.
std::chrono::seconds delay(const std::string& value, bool reset) {
  auto seconds = decimal(value);
  if (!seconds && !reset && value != "0") {
    const auto date = curl_getdate(value.c_str(), nullptr);
    if (date > 0) seconds = date;
  }
  if (seconds >= 1000000000) {
    const auto now = static_cast<uint64_t>(std::time(nullptr));
    seconds = seconds > now ? seconds - now : 0;
  }
  return std::chrono::seconds(std::min<uint64_t>(seconds, kMaxWait.count()));
}

struct Response {
  size_t limit;
  std::string body;
  bool exhausted = false;
  std::chrono::seconds retry{}, reset{};

  static size_t append(char* data, size_t size, size_t count, void* out) {
    auto& r = *static_cast<Response*>(out);
    const size_t n = size * count;
    if (n > r.limit - r.body.size()) return 0;
    r.body.append(data, n);
    return n;
  }

  static size_t header(char* data, size_t size, size_t count, void* out) {
    auto& r = *static_cast<Response*>(out);
    const size_t n = size * count;
    const std::string_view line(data, n);
    const auto colon = line.find(':');
    if (colon == line.npos || n > 256) return n;
    const auto name = lowerCase(std::string(line.substr(0, colon)));
    const auto first = line.find_first_not_of(" \t\r\n", colon + 1);
    if (first == line.npos) return n;
    const std::string value(line.substr(first, line.find_last_not_of(" \t\r\n") - first + 1));
    if (name == "retry-after") r.retry = std::max(r.retry, delay(value, false));
    if (name == "ratelimit-reset" || name == "x-ratelimit-reset")
      r.reset = std::max(r.reset, delay(value, true));
    if (name == "ratelimit-remaining" || name == "x-ratelimit-remaining" ||
        name == "x-ratelimit-remaining-second")
      r.exhausted |= value == "0";
    return n;
  }
};

// One worker at a time, including across watch replacements. Never queue
// a charge behind another one, or infer a daily balance from local use.
struct Limits {
  std::mutex mutex;
  std::array<Clock::time_point, 5> starts{};
  size_t next = 0;
  Clock::time_point resume{}, download{};

  bool admit(bool charge) {
    const auto now = Clock::now();
    if (now < resume || (charge && now < download) || now < starts[next] + 1s) return false;
    starts[next] = now;
    next = (next + 1) % starts.size();
    return true;
  }

  void observe(long status, const Response& r) {
    auto wait = r.retry;
    if (r.exhausted || status == 429) wait = std::max({wait, r.reset, 1s});
    resume = std::max(resume, Clock::now() + wait);
  }

  void balance(long status, const json& body, std::chrono::seconds retry) {
    const auto remaining = body.find("remaining");
    if (status != 406 && (remaining == body.end() || (*remaining != 0 && *remaining != "0"))) return;
    const auto reset = server_json::unixTime(text(body, "reset_time_utc"));
    const auto seconds = reset - std::time(nullptr);
    // If neither reset nor Retry-After is usable, fail closed for a day.
    // The last successful link is still usable now.
    if (seconds > 0 && seconds <= kMaxWait.count()) retry = std::chrono::seconds(seconds);
    download = Clock::now() + (retry > 0s ? retry : 24h);
  }
};

Limits limits;

// One fresh connection, one exact candidate, no redirects. In particular
// never replay a POST on a stale connection or a refused HTTP/2 stream.
server_http::Reply transfer(const server_http::Candidate& at, const std::string& path, const std::string& post,
                            Response& r, Cancel cancel) {
  const auto until = Clock::now() + 4s;
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl || cancel ||
      curl_easy_setopt(curl.get(), CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1)) ||
      curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, Response::append) ||
      curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &r) ||
      curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, Response::header) ||
      curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &r) ||
      curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 1500L) ||
      curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 4000L) ||
      (!post.empty() && curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, post.c_str()))) return {};
  const server_http::Request request{path, {}, [&] { return cancel || Clock::now() >= until; }, {}, false};
  auto reply = server_http::perform(curl.get(), {at}, request);
  limits.observe(reply.status, r);
  return reply;
}

Error failure(long status) {
  if (status == 401 || status == 403) return Error::Denied;
  if (status == 406 || status == 429) return Error::Quota;
  if (status == 404 || status == 410) return Error::Expired;
  return Error::Failed;
}

SubtitleSearch::Result<json> api(const std::string& path, const std::string& post, Cancel cancel) {
  if (kConsumer.empty() || cancel) return Error::Unavailable;
  if (!limits.admit(!post.empty())) return Error::Quota;
  server_http::Candidate at{"https://api.opensubtitles.com/api/v1",
                            {"Accept: application/json", "User-Agent: VideoFrameVR v" VIDEOFRAMEVR_VERSION,
                             "Api-Key: " + std::string(kConsumer)}};
  if (!post.empty()) at.headers.push_back("Content-Type: application/json");
  Response r{kPageLimit, {}};
  const auto reply = transfer(at, path, post, r, cancel);
  // A cancellation or lost response after sending cannot undo a charge.
  auto body = r.body.find('\0') == r.body.npos ? json::parse(r.body, nullptr, false) : json();
  if (!post.empty()) limits.balance(reply.status, body, r.retry);
  if (cancel) return Error::Expired;
  if (reply.code != CURLE_OK || reply.status != 200 || !body.is_object()) return failure(reply.status);
  return body;
}

std::string languageCode(std::string code) {
  if (code.size() > 8) return {};
  code = lowerCase(std::move(code));
  if (code == "eng") return "en";
  if (code == "deu" || code == "ger") return "de";
  if (code == "spa") return "es";
  if (code == "fra" || code == "fre") return "fr";
  if (code == "jpn") return "ja";
  if (code == "por" || code == "pt-pt") return "pt";
  if (code == "zh-hans") return "zh-cn";
  if (code == "zh-hant") return "zh-tw";
  if (code == "pt-br" || code == "zh-cn" || code == "zh-tw" || code == "es-mx") return code;
  if ((code.size() != 2 && code.size() != 3) ||
      code.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != code.npos) return {};
  return code;
}

uint64_t id(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end()) return 0;
  if (it->is_number_unsigned()) return it->get<uint64_t>();
  return decimal(text(row, key));
}

std::string label(const json& attributes) {
  const auto name = text(attributes, "release");
  if (name.empty() || name.size() > 160 || name.find_first_of("/\\?#") != name.npos ||
      std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
    return "OpenSubtitles";
  return name;
}

SubtitleSearch::Result<Hits> find(MovieTvItem::Type type, uint64_t imdb, uint64_t tmdb,
                                  const std::string& language, Cancel cancel) {
  const bool movie = type == MovieTvItem::Type::Movie;
  if (!movie && type != MovieTvItem::Type::Episode) return Error::Unavailable;
  const auto code = languageCode(language);
  if (code.empty() || (imdb == 0) == (tmdb == 0) || cancel) return Error::Unavailable;
  auto query = imdb ? "imdb_id=" + std::to_string(imdb) + "&languages=" + code
                    : "languages=" + code + "&tmdb_id=" + std::to_string(tmdb);
  query += movie ? "&type=movie" : "&type=episode";
  std::unique_lock lock(limits.mutex, std::try_to_lock);
  if (!lock) return Error::Unavailable;
  auto result = api("/subtitles?" + query, {}, cancel);
  lock.unlock();
  if (auto* error = std::get_if<Error>(&result)) return *error;
  const auto& body = std::get<json>(result);
  const auto rows = body.find("data");
  if (rows == body.end() || !rows->is_array()) return Error::Failed;
  Hits hits;
  for (const auto& row : *rows) {
    if (cancel) return Error::Expired;
    const auto& a = server_json::member(row, "attributes");
    if (languageCode(text(a, "language")) != code) continue;
    const auto& feature = server_json::member(a, "feature_details");
    const auto key = imdb ? "imdb_id" : "tmdb_id";
    // A parent series or a missing identifier cannot verify this episode.
    if (id(feature, key) != (imdb ? imdb : tmdb)) continue;
    // TMDB numbers can refer to both a movie and an episode. IMDb title
    // IDs stand alone, but never accept a contradictory result.
    if ((tmdb || feature.contains("feature_type")) &&
        text(feature, "feature_type") != (movie ? "Movie" : "Episode")) continue;
    SubtitleHit hit;
    hit.name = label(a);
    hit.language = code;
    hit.codec = "srt";
    hit.hearingImpaired = server_json::flag(a, "hearing_impaired");
    hit.forced = server_json::flag(a, "foreign_parts_only");
    const double fps = server_json::number<double>(a, "fps");
    if (fps > 0 && fps <= 240) hit.fps = fps;
    const auto& files = server_json::array(a, "files");
    size_t index = 0;
    for (const auto& file : files) {
      if (cancel) return Error::Expired;
      ++index;
      const auto number = id(file, "file_id");
      if (!number) continue;
      hit.reference = std::to_string(number);
      if (std::any_of(hits.begin(), hits.end(), [&](const auto& h) { return h.reference == hit.reference; }))
        continue;
      hits.push_back(hit);
      if (files.size() > 1) hits.back().name += " (" + std::to_string(index) + ")";
      if (hits.size() == 32) return hits;
    }
  }
  return hits;
}

SubtitleSearch::Result<SubtitleFile> fetch(uint64_t fileId, Cancel cancel) {
  if (!fileId || cancel) return Error::Unavailable;
  std::unique_lock lock(limits.mutex, std::try_to_lock);
  if (!lock) return Error::Unavailable;
  const auto post = json{{"file_id", fileId}, {"sub_format", "srt"}}.dump();
  auto result = api("/download", post, cancel);
  if (auto* error = std::get_if<Error>(&result)) return *error;
  const auto link = text(std::get<json>(result), "link");
  if (link.size() > 8192 || link.find_first_of("#\\") != link.npos || link.find("/../") != link.npos ||
      std::any_of(link.begin(), link.end(), [](unsigned char c) { return c <= 32 || c == 127; }))
    return Error::Failed;
  const auto split = link.find("/download/");
  if (split == link.npos) return Error::Failed;
  const auto base = link.substr(0, split);
  if (base != "https://www.opensubtitles.com" && base != "https://dl.opensubtitles.com") return Error::Failed;
  if (cancel) return Error::Expired;
  Response file{MovieTvSubtitle::textLimit, {}};
  const auto reply = transfer({base, {}}, link.substr(split), {}, file, cancel);
  lock.unlock();
  if (cancel) return Error::Expired;
  if (reply.code != CURLE_OK || reply.status != 200) return failure(reply.status);
  auto track = MovieTvSubtitle::fromText(file.body, "srt", cancel);
  if (!track) return Error::Failed;
  return SubtitleFile{track->path(), "OpenSubtitles", {}, false, std::move(track), {}, {}};
}

}  // namespace

DirectSubtitles openSubtitles() {
  if (kConsumer.empty()) return {};
  return {find, fetch};
}
