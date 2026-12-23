// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_subtitles.h"

#include "file_util.h"
#include "movietv_stream.h"

extern "C" {
#include <libavformat/avformat.h>
}

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

std::string_view format(std::string codec) {
  for (char& c : codec) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (codec == "sup" || codec == "pgs" || codec == "hdmv_pgs_subtitle") return "sup";
  if (codec == "srt" || codec == "subrip") return "srt";
  if (codec == "ass" || codec == "ssa") return "ass";
  if (codec == "vtt" || codec == "webvtt") return "webvtt";
  return {};
}

struct Body {
  int fd;
  size_t limit;
  size_t length = 0;

  size_t write(const char* data, size_t n) {
    if (n > limit - length || ::pwrite(fd, data, n, static_cast<off_t>(length)) != static_cast<ssize_t>(n))
      return 0;
    length += n;
    return n;
  }
};

// Write straight into the anonymous file. A redirect starts again at
// offset zero; truncate to the final response before publishing the path.
size_t append(char* data, size_t size, size_t count, void* out) {
  return static_cast<Body*>(out)->write(data, size * count);
}

// Servers can label both text and picture subtitles as HTML. Probe the
// bytes without a filename or MIME hint; don't pass error pages or playlists
// to the player as local files.
bool matches(const Body& body, std::string_view expected) {
  const size_t n = std::min<size_t>(body.length, 256u << 10);
  std::vector<unsigned char> bytes(n + AVPROBE_PADDING_SIZE);
  if (::pread(body.fd, bytes.data(), n, 0) != static_cast<ssize_t>(n)) return false;
  AVProbeData probe{"", bytes.data(), static_cast<int>(n), nullptr};
  int score = AVPROBE_SCORE_RETRY;
  const auto* found = av_probe_input_format2(&probe, 1, &score);
  return found && expected == found->name;
}

}  // namespace

std::shared_ptr<MovieTvSubtitle> MovieTvSubtitle::create() {
  std::shared_ptr<MovieTvSubtitle> track(new MovieTvSubtitle);
  track->fd_ = ::memfd_create("subtitle", MFD_CLOEXEC);
  if (track->fd_ < 0) return {};
  track->path_ = "/proc/self/fd/" + std::to_string(track->fd_);
  return track;
}

std::shared_ptr<const MovieTvSubtitle> MovieTvSubtitle::fromText(const std::string& text, const std::string& codec,
                                                                 const std::atomic<bool>& cancel) {
  const auto expected = format(codec);
  if (cancel || expected.empty() || expected == "sup" || text.empty() || text.size() > textLimit ||
      !validUtf8(text)) return {};
  auto track = create();
  if (!track) return {};
  Body body{track->fd_, textLimit};
  if (body.write(text.data(), text.size()) != text.size() || !matches(body, expected) || cancel) return {};
  return track;
}

std::shared_ptr<const MovieTvSubtitle> MovieTvSubtitle::open(const MovieTvFile& file, const std::string& codec,
                                                             const std::atomic<bool>& cancel, Budget& budget) {
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(budget.until - Clock::now());
  if (cancel || left.count() <= 0 || !budget.attempts || !budget.bytes) return {};
  const auto expected = format(codec);
  if (expected.empty()) return {};
  --budget.attempts;
  auto track = create();
  if (!track) return {};
  Body body{track->fd_, std::min<size_t>(budget.bytes, expected == "sup" ? 64u << 20 : textLimit)};
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl) return {};
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, append);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 1500L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, static_cast<long>(left.count()));
  const server_http::Request request{file.path, [&] { body.length = 0; },
                                     [&] { return cancel || Clock::now() >= budget.until; },
                                     file.unverifiedHost};
  const auto reply = server_http::perform(curl.get(), {file.at}, request);
  if (!cancel && reply.status == 401) {
    budget.attempts = 0;
    if (file.onRefused) file.onRefused();
  }
  if (reply.code != CURLE_OK || reply.status != 200 || !body.length || request.cancelled() ||
      ::ftruncate(body.fd, static_cast<off_t>(body.length)) != 0 || !matches(body, expected)) return {};
  budget.bytes -= body.length;
  return track;
}

MovieTvSubtitle::~MovieTvSubtitle() {
  if (fd_ >= 0) ::close(fd_);
}
