// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "jellyfin_login.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace jellyfin {

using Error = MovieTvError;
using Reason = Error::Reason;
using server_json::json;
using server_json::text;

MovieTvResult<json> quickConnect(MovieTvServer& server, const MovieTvClient::ShowCode& show,
                                 MovieTvBrowse::Cancel cancel) {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  const auto expiry = Clock::now() + 5min;
  auto created = request.anonymous(server, "/QuickConnect/Initiate", cancel, Method::Post);
  if (auto* error = std::get_if<Error>(&created)) return *error;
  const auto& start = std::get<json>(created);
  const auto code = text(start, "Code");
  const auto secret = text(start, "Secret");
  auto matches = [&](const json& reply) {
    return reply.contains("Authenticated") && reply["Authenticated"].is_boolean() &&
           text(reply, "Code") == code && text(reply, "Secret") == secret &&
           (!reply.contains("DeviceId") || text(reply, "DeviceId") == server.credentials.deviceId);
  };
  if (code.size() != 6 || code.find_first_not_of("0123456789") != code.npos ||
      secret.empty() || secret.size() > 1024 || secret == code || !matches(start) ||
      server_json::flag(start, "Authenticated")) return Error{Reason::InvalidReply};
  if (!cancel) show(code);
  while (!cancel) {
    const auto next = std::min(expiry, Clock::now() + 2s);
    while (!cancel && Clock::now() < next) std::this_thread::sleep_for(50ms);
    if (cancel) break;
    if (Clock::now() >= expiry) return Error{Reason::Expired};
    auto poll = request.pollApproval(server, secret, cancel);
    if (auto* error = std::get_if<Error>(&poll)) return *error;
    const auto& status = std::get<json>(poll);
    if (!matches(status)) return Error{Reason::InvalidReply};
    if (!server_json::flag(status, "Authenticated")) continue;
    // Approval can take minutes. Recheck the machine before the exchange.
    if (auto error = identify(server, cancel)) return *error;
    if (Clock::now() >= expiry) return Error{Reason::Expired};
    return request.anonymous(server, "/Users/AuthenticateWithQuickConnect", cancel, Method::Post, {{"Secret", secret}});
  }
  return Error{Reason::Unreachable};
}

}  // namespace jellyfin
