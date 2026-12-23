// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_source.h"

#include "location.h"
#include "range_fingerprint.h"
#include "stash_http.h"

#include <chrono>
#include <map>
#include <mutex>
#include <utility>

namespace {
using Reason = MovieTvError::Reason;
std::mutex mutex;
std::map<std::string, std::shared_ptr<MovieTvSource>> registrations;
uint64_t nextInput = 0;

// Test range support once on the resolving worker. Neither mpv's open
// callback nor a second reader needs to wait for a network probe.
MovieTvResult<uint64_t> probe(CURL* curl, const MovieTvFile& file, MovieTvBrowse::Cancel cancel) {
  HttpRange range;
  std::string bytes;
  curl_easy_setopt(curl, CURLOPT_RANGE, "0-0");
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HttpRange::header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &range);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stashAppend<16384>);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  const server_http::Request request{file.path, [&] { bytes.clear(); range = {}; },
                                     [&] { return cancel || std::chrono::steady_clock::now() >= until; },
                                     file.unverifiedHost};
  const auto reply = server_http::perform(curl, {file.at}, request);
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (reply.status == 401) return MovieTvError{Reason::Refused};
  if (reply.status == 402 || reply.status == 403) return MovieTvError{Reason::PlaybackDenied};
  if (reply.code != CURLE_OK || reply.status != 206 || bytes.size() != 1 ||
      range.from || range.to || !range.total || range.total > INT64_MAX) return MovieTvError{Reason::NoDirectPlay};
  return range.total;
}
}  // namespace

MovieTvResult<MovieTvFingerprint> movieTvFingerprint(const MovieTvFile& file, MovieTvBrowse::Cancel cancel) {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl || cancel) return MovieTvError{Reason::Unreachable};
  server_http::Reply reply;
  const auto answer = rangeFingerprint(curl.get(), [&](CURL* c, const auto& restart, const std::string& validator) {
    // perform replaces the handle's header list with the candidate's.
    auto at = file.at;
    if (!validator.empty()) at.headers.push_back("If-Range: " + validator);
    reply = server_http::perform(c, {at}, {file.path, restart, [&] { return cancel.load(); },
                                            file.unverifiedHost, false});
    return reply.code == CURLE_OK ? reply.status : 0L;
  });
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (reply.status == 401) {
    if (file.onRefused) file.onRefused();
    return MovieTvError{Reason::Refused};
  }
  if (reply.status == 402 || reply.status == 403) return MovieTvError{Reason::PlaybackDenied};
  if (reply.status == 404 || reply.status == 410) return MovieTvError{Reason::NoVersions};
  if (reply.code != CURLE_OK || reply.status >= 500) return MovieTvError{Reason::Unreachable};
  if (answer.print.oshash.empty() || answer.ifRange.empty()) return MovieTvError{Reason::InvalidReply};
  return MovieTvFingerprint{answer.print, answer.ifRange};
}

MovieTvResult<MovieTvStream::Handle> MovieTvStream::open(MovieTvFile file, MovieTvBrowse::Cancel cancel,
                                                        std::shared_ptr<std::atomic<uint64_t>> received) {
  if (cancel) return MovieTvError{Reason::Unreachable};
  auto locator = movieTvLocator(file.serverId, file.item, file.version, file.fileName);
  if (locator.empty()) return MovieTvError{Reason::InvalidReply};
  auto source = std::make_shared<MovieTvSource>();
  source->request = server_http::FileRequest::make(file.at, file.path, file.unverifiedHost);
  if (!source->request) return MovieTvError{Reason::InvalidReply};
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  if (!curl) return MovieTvError{Reason::Unreachable};
  auto length = probe(curl.get(), file, cancel);
  if (auto* error = std::get_if<MovieTvError>(&length)) return *error;
  source->length = std::get<uint64_t>(length);
  source->received = std::move(received);
  source->onRefused = std::move(file.onRefused);

  std::shared_ptr<MovieTvStream> handle(new MovieTvStream);
  handle->source_ = source;
  std::lock_guard lock(mutex);
  // Even two parts with identical basenames can be live during a switch.
  locator.insert(locator.rfind('/'), "/" + std::to_string(++nextInput));
  handle->locator_ = std::move(locator);
  registrations.emplace(handle->locator_, std::move(source));
  return handle;
}

MovieTvStream::~MovieTvStream() {
  source_->state = MovieTvSource::State::Invalid;
  std::lock_guard lock(mutex);
  registrations.erase(locator_);
}

std::shared_ptr<MovieTvSource> movieTvSource(const std::string& locator) {
  std::lock_guard lock(mutex);
  const auto it = registrations.find(locator);
  if (it == registrations.end() || !it->second->active()) return {};
  return it->second;
}
