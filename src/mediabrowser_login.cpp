// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_browse.h"

namespace mediabrowser {
namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using Cancel = MovieTvBrowse::Cancel;
using ShowCode = MovieTvClient::ShowCode;
using server_json::json;
using server_json::member;
using server_json::text;

struct Addresses {
  std::string first, fallback;
};

Addresses addresses(std::string base, const std::string& suffix) {
  if (base.size() > 4096) return {};
  const auto first = base.find_first_not_of(' ');
  if (first == base.npos) return {};
  base = withoutWebClient(base.substr(first, base.find_last_not_of(' ') - first + 1));
  while (!base.empty() && base.back() == '/') base.pop_back();
  if (base.empty() || base.find_first_of("\r\n\t ") != base.npos) return {};
  const auto scheme = base.find("://");
  const auto path = base.find('/', scheme == base.npos ? 0 : scheme + 3);
  if (path == base.npos || base.size() - path < suffix.size() ||
      base.compare(base.size() - suffix.size(), suffix.size(), suffix) != 0) base += suffix;

  std::string https;
  if (scheme == base.npos) {
    const auto host = base.substr(0, base.find('/'));
    const auto bracket = host.find(']');
    if (host.find(':', bracket == host.npos ? 0 : bracket + 1) == host.npos) {
      // Keep numeric addresses on their existing port and protocol.
      if (bracket == host.npos && host.find_first_not_of("0123456789.") != host.npos)
        https = "https://" + base;
      base.insert(host.size(), ":8096");
    }
    base = "http://" + base;
  }
  if (base.size() > 4096) return {};
  if (https.empty()) return {base, {}};
  return {https, base};
}

MovieTvResult<json> authenticate(const Api& api, MovieTvClient::Checked& target,
                                 const MovieTvLogin::Credentials& credentials, const ShowCode& show, Cancel cancel) {
  if (const auto* login = std::get_if<MovieTvLogin::Password>(&credentials)) {
    if (login->username.find_first_not_of(' ') == login->username.npos) return Error{Reason::InvalidReply};
    const json body{{"Username", login->username}, {"Pw", login->password}};
    return api.request.anonymous(target.server, "/Users/AuthenticateByName", cancel, Method::Post, body);
  }
  if (!api.quickConnect || !target.quickConnect || !show) return Error{Reason::InvalidReply};
  return api.quickConnect(target.server, show, cancel);
}

std::optional<Error> accept(const Http& request, MovieTvServer& server, const json& result) {
  const auto& user = member(result, "User");
  if (text(result, "ServerId") != server.machineId || text(user, "ServerId") != server.machineId)
    return Error{Reason::WrongServer};
  auto& credentials = server.credentials;
  credentials.userId = text(user, "Id");
  credentials.token = text(result, "AccessToken");
  const auto at = directOrigin(server);
  if (!at || !request.authorizedOrigin(server, *at)) return Error{Reason::InvalidReply};
  const auto& session = member(result, "SessionInfo");
  if ((session.contains("DeviceId") && text(session, "DeviceId") != credentials.deviceId) ||
      (session.contains("UserId") && text(session, "UserId") != credentials.userId) ||
      (session.contains("ServerId") && text(session, "ServerId") != server.machineId))
    return Error{Reason::WrongServer};
  return {};
}

}  // namespace

MovieTvResult<MovieTvClient::Checked> Client::inspect(
    const Found& target, const std::string& unverifiedHost, Cancel cancel) const {
  MovieTvServer server;
  server.service = service().id;
  const auto bases = addresses(target.base, api.suffix);
  server.typed = bases.first;
  server.unverifiedHost = unverifiedHost;
  server.machineId = target.machineId;
  if (auto error = api.identify(server, cancel)) {
    if (!error->connectFailed || bases.fallback.empty() || !unverifiedHost.empty() || cancel) return *error;
    server.typed = bases.fallback;
    if (auto failed = api.identify(server, cancel)) return *failed;
  }
  if (!api.quickConnect) return Checked{std::move(server), false};
  auto enabled = api.request.anonymous(server, "/QuickConnect/Enabled", cancel);
  if (cancel) return Error{Reason::Unreachable};
  const auto* flag = std::get_if<json>(&enabled);
  return Checked{std::move(server), flag && *flag == true};
}

MovieTvResult<MovieTvClient::Candidates> Client::signInAt(
    Checked target, const MovieTvLogin::Credentials& credentials, ShowCode show, Cancel cancel) const {
  auto& server = target.server;
  if (server.service != service().id || !identifier(server.machineId) ||
      !identifier(server.credentials.deviceId) || !server.credentials.token.empty())
    return Error{Reason::InvalidAddress};
  if (auto error = api.identify(server, cancel)) return *error;
  auto result = authenticate(api, target, credentials, show, cancel);
  if (auto* error = std::get_if<Error>(&result)) return *error;
  const auto& reply = std::get<json>(result);
  if (auto error = accept(api.request, server, reply)) return *error;
  const auto name = text(member(reply, "User"), "Name");
  if (validMovieTvLoginName(name)) server.loginName = name;
  else if (const auto* login = std::get_if<MovieTvLogin::Password>(&credentials);
           login && validMovieTvLoginName(login->username))
    server.loginName = login->username;
  Candidates candidates;
  candidates.push_back(std::move(server));
  return candidates;
}

}  // namespace mediabrowser
