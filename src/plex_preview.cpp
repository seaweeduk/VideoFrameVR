// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_preview.h"

#include "plex_home.h"
#include "plex_request.h"
#include "range_fingerprint.h"
#include "stash_images.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <map>
#include <string_view>

namespace plex {
namespace {

using Clock = std::chrono::steady_clock;
using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;
using Image = MovieTvPreview::Image;
using Result = MovieTvPreview::Result;
constexpr size_t kLimit = 1024 * 1024;  // one JPEG or index table

struct Revision {
  uint64_t size = 0;
  std::string etag, modified;

  bool matches(const Revision& other) const {
    return size == other.size && etag == other.etag && modified == other.modified;
  }
};

struct Response {
  CURL* ranged = nullptr;
  HttpRange range;
  Revision revision;
  std::optional<uint64_t> length;
  std::string body;
  size_t limit = kLimit;

  static size_t header(char* data, size_t size, size_t count, void* to) {
    auto& r = *static_cast<Response*>(to);
    const std::string_view line(data, size * count);
    if (line.substr(0, 5) == "HTTP/") {
      // A server ignoring Range may stream the whole index with no length.
      // Stop at the status line, before collecting any of that body.
      long status = 0;
      if (r.ranged && curl_easy_getinfo(r.ranged, CURLINFO_RESPONSE_CODE, &status) == CURLE_OK &&
          status == 200) return 0;
      r.range = {};
      r.revision = {};
      r.length.reset();
      return line.size();
    }
    const auto colon = line.find(':');
    if (colon == line.npos || colon > 16) return line.size();
    std::string key(line.substr(0, colon));
    for (char& c : key) c = std::tolower(static_cast<unsigned char>(c));
    auto value = line.substr(colon + 1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    if (key == "content-range") {
      if (r.range.total) return 0;
      HttpRange::header(data, size, count, &r.range);
      if (!r.range.total) return 0;
      r.revision.size = r.range.total;
    } else if (key == "content-length") {
      uint64_t bytes;
      const auto end = value.data() + value.size();
      const auto parsed = std::from_chars(value.data(), end, bytes);
      if (r.length || parsed.ec != std::errc() || parsed.ptr != end || bytes > r.limit) return 0;
      r.length = bytes;
    } else if (key == "etag" || key == "last-modified") {
      auto& tag = key == "etag" ? r.revision.etag : r.revision.modified;
      if (!tag.empty() || value.empty() || value.size() > 256) return 0;
      tag = value;
    }
    return line.size();
  }

  static size_t append(char* data, size_t size, size_t count, void* to) {
    auto& r = *static_cast<Response*>(to);
    const size_t bytes = size * count;
    if (bytes > r.limit - r.body.size()) return 0;
    r.body.append(data, bytes);
    return bytes;
  }
};

enum class Reply { Data, Unsupported, Invalid, Refused, Unreachable };

// One deadline across the offset request, all ranges and any redirects.
struct Lookup {
  const server_http::Candidate& at;
  const std::string& unverifiedHost;
  Cancel cancel;
  std::string path;
  Clock::time_point until = Clock::now() + std::chrono::seconds(2);
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl{curl_easy_init(), curl_easy_cleanup};
  Response response;

  bool stopped() const { return cancel || Clock::now() >= until; }

  Reply get(const std::string& url, uint32_t first = 0, size_t bytes = 0) {
    if (!curl || stopped()) return Reply::Unreachable;
    auto* handle = curl.get();
    curl_easy_reset(handle);
    if (bytes) {
      const auto range = std::to_string(first) + "-" + std::to_string(first + bytes - 1);
      if (curl_easy_setopt(handle, CURLOPT_RANGE, range.c_str()) != CURLE_OK) return Reply::Unreachable;
    }
    curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, Response::header);
    curl_easy_setopt(handle, CURLOPT_HEADERDATA, &response);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Response::append);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
    auto restart = [&] {
      response = {};
      if (bytes) response.ranged = handle;
      response.limit = bytes ? bytes : kLimit;
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now());
      curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, std::max(1L, static_cast<long>(left.count())));
    };
    const server_http::Request request{url, restart, [&] { return stopped(); }, unverifiedHost};
    const auto r = server_http::perform(handle, {at}, request);
    if (stopped()) return Reply::Unreachable;
    if (r.status == 401) return Reply::Refused;
    if (r.status == 402 || r.status == 403 || r.elsewhere) return Reply::Invalid;
    if (r.status == 400 || r.status == 404 || r.status == 405 || r.status == 501) return Reply::Unsupported;
    if (r.status == 408 || r.status == 429 || r.status >= 500) return Reply::Unreachable;
    if (r.code == CURLE_WRITE_ERROR) return Reply::Invalid;
    if (r.code != CURLE_OK) return Reply::Unreachable;
    if (response.length && *response.length != response.body.size()) return Reply::Invalid;
    const auto& range = response.range;
    if (!bytes) return r.status == 200 && !range.total ? Reply::Data : Reply::Invalid;
    if (r.status != 206 || range.from != first || range.to != first + bytes - 1 ||
        !response.length || response.body.size() != bytes) return Reply::Invalid;
    return Reply::Data;
  }
};

uint32_t word(const std::string& data, size_t i) {
  const auto* p = reinterpret_cast<const unsigned char*>(data.data() + i);
  return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
}

struct Table {
  struct Entry { uint32_t tick, offset; };
  Revision revision;
  uint32_t multiplier = 0;
  std::vector<Entry> entries;  // includes the terminal offset

  Reply load(Lookup& lookup, int64_t durationMs) {
    auto reply = lookup.get(lookup.path, 0, 64);
    if (reply != Reply::Data) return reply;
    const auto& header = lookup.response.body;
    if (header.compare(0, 8, "\x89" "BIF\r\n\x1a\n") || word(header, 8) != 0) return Reply::Invalid;
    const uint32_t count = word(header, 12);
    multiplier = word(header, 16);
    if (!multiplier) multiplier = 1000;  // BIF defaults to one second per tick.
    revision = lookup.response.revision;
    if (!count || count >= kLimit / 8 || revision.size > UINT32_MAX) return Reply::Invalid;
    const size_t bytes = 8 * (count + 1);
    if (64 + bytes >= revision.size) return Reply::Invalid;
    reply = lookup.get(lookup.path, 64, bytes);
    if (reply != Reply::Data) return reply;
    if (!revision.matches(lookup.response.revision)) return Reply::Invalid;
    const auto& data = lookup.response.body;
    entries.reserve(count + 1);
    for (size_t i = 0; i <= count; ++i) {
      const Entry e{word(data, i * 8), word(data, i * 8 + 4)};
      if (!i && e.offset < 64 + bytes) return Reply::Invalid;
      if (i && (e.tick <= entries.back().tick || e.offset <= entries.back().offset ||
                e.offset - entries.back().offset > kLimit)) return Reply::Invalid;
      if (i == count) {
        if (e.tick != UINT32_MAX || e.offset != revision.size) return Reply::Invalid;
      } else {
        const uint64_t ms = uint64_t(e.tick) * multiplier;
        if (ms > INT64_MAX || (durationMs && ms >= uint64_t(durationMs))) return Reply::Invalid;
      }
      entries.push_back(e);
    }
    return Reply::Data;
  }

  Reply slice(Lookup& lookup, int64_t ms, int64_t durationMs, Image& image) const {
    const auto next = std::upper_bound(entries.begin(), entries.end() - 1, ms / multiplier,
                                       [](int64_t tick, Entry e) { return tick < e.tick; });
    if (next == entries.begin()) return Reply::Invalid;
    const auto& cell = *(next - 1);
    image.beginMs = int64_t(cell.tick) * multiplier;
    image.endMs = next->tick == UINT32_MAX ? durationMs : int64_t(next->tick) * multiplier;
    if (!image.endMs) {
      image.beginMs = ms;
      image.endMs = ms + 1;
    }
    const auto reply = lookup.get(lookup.path, cell.offset, next->offset - cell.offset);
    if (reply == Reply::Data && !revision.matches(lookup.response.revision)) return Reply::Invalid;
    return reply;
  }
};

struct Offset {};
struct NeedTable {};
struct Missing {};
using Route = std::variant<Offset, NeedTable, Table, Missing>;
using Indexes = std::map<std::string, Route>;

Reply fetch(Lookup& lookup, Indexes& indexes, Route& route, int64_t ms, int64_t durationMs, Image& image) {
  if (std::holds_alternative<Offset>(route)) {
    const auto reply = lookup.get(lookup.path + "/" + std::to_string(ms));
    if (reply != Reply::Unsupported) {
      image.beginMs = ms;
      image.endMs = ms + 1;
      return reply;
    }
    route = NeedTable{};
  }
  if (std::holds_alternative<NeedTable>(route)) {
    Table table;
    const auto reply = table.load(lookup, durationMs);
    if (reply != Reply::Data) return reply;
    // Keep at most four full tables even on a title with many parts.
    size_t kept = 0;
    for (auto& entry : indexes)
      if (std::holds_alternative<Table>(entry.second) && ++kept >= 4) entry.second = NeedTable{};
    route = std::move(table);
  }
  return std::get<Table>(route).slice(lookup, ms, durationMs, image);
}

}  // namespace

MovieTvClient::Preview preview(const MovieTvPlay& play) {
  if (!validId(play.item) || !validId(play.version)) return {};
  return [id = play.server, indexes = Indexes{}](const MovieTvServer& server, const MovieTvOrigin& origin,
                                                const MovieTvPart& part, int64_t ms, Cancel cancel) mutable -> Result {
    if (cancel) return MovieTvError{Reason::Unreachable};
    if (server.id != id || !validId(part.id) || ms < 0 || ms == INT64_MAX)
      return MovieTvError{Reason::InvalidAddress};
    if (part.previewIndex != "sd") return {};
    const auto at = authorizedOrigin(server, origin, "Linux", "*/*");
    if (!at) return MovieTvError{Reason::InvalidAddress};
    const double length = part.duration * 1000;
    if (!std::isfinite(length) || length < 0 || length >= double(INT64_MAX)) return {};
    const int64_t durationMs = std::llround(length);
    if (durationMs && ms >= durationMs) return MovieTvError{Reason::InvalidAddress};
    auto& route = indexes[part.id];
    if (std::holds_alternative<Missing>(route)) return {};
    Lookup lookup{*at, server.unverifiedHost, cancel, "/library/parts/" + part.id + "/indexes/sd"};
    Image image;
    const auto reply = fetch(lookup, indexes, route, ms, durationMs, image);
    if (lookup.stopped() || reply == Reply::Unreachable) return MovieTvError{Reason::Unreachable};
    if (reply == Reply::Refused) return MovieTvError{Reason::Refused};
    const bool decoded = reply == Reply::Data &&
                         decodePreviewJpeg(lookup.response.body, image.pixels, image.width, image.height);
    if (lookup.stopped()) return MovieTvError{Reason::Unreachable};
    if (decoded) return image;
    route = Missing{};
    return {};
  };
}

}  // namespace plex
