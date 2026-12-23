#include "jellyfin_login.h"

#include "jellyfin_client.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace {

using Error = MovieTvError;
using Reason = Error::Reason;
using Cancel = MovieTvBrowse::Cancel;
using ShowCode = MovieTvClient::ShowCode;
using jellyfin::anonymous;
using jellyfin::Method;
using server_json::json;
using server_json::member;
using server_json::text;

std::string address(std::string base) {
  if (base.size() > 4096) return {};
  const auto first = base.find_first_not_of(' ');
  if (first == base.npos) return {};
  base = base.substr(first, base.find_last_not_of(' ') - first + 1);
  while (!base.empty() && base.back() == '/') base.pop_back();
  if (base.empty() || base.find_first_of("\r\n\t ") != base.npos) return {};
  if (base.find("://") == base.npos) {
    const auto end = base.find('/');
    const auto host = base.substr(0, end);
    const auto bracket = host.find(']');
    if (host.find(':', bracket == host.npos ? 0 : bracket + 1) == host.npos)
      base.insert(host.size(), ":8096");
    base = "http://" + base;
  }
  return base;
}

MovieTvResult<json> quickConnect(MovieTvServer& server, const ShowCode& show, Cancel cancel) {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  const auto expiry = Clock::now() + 5min;
  auto created = anonymous(server, "/QuickConnect/Initiate", cancel, Method::Post);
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
    auto poll = jellyfin::pollApproval(server, secret, cancel);
    if (auto* error = std::get_if<Error>(&poll)) return *error;
    const auto& status = std::get<json>(poll);
    if (!matches(status)) return Error{Reason::InvalidReply};
    if (!server_json::flag(status, "Authenticated")) continue;
    // Approval can take minutes. Recheck the machine before the exchange.
    if (auto error = jellyfin::identify(server, cancel)) return *error;
    if (Clock::now() >= expiry) return Error{Reason::Expired};
    return anonymous(server, "/Users/AuthenticateWithQuickConnect", cancel, Method::Post, {{"Secret", secret}});
  }
  return Error{Reason::Unreachable};
}

MovieTvResult<json> authenticate(MovieTvClient::Checked& target, const MovieTvLogin::Credentials& credentials,
                                 const ShowCode& show, Cancel cancel) {
  if (const auto* login = std::get_if<MovieTvLogin::Password>(&credentials)) {
    if (login->username.find_first_not_of(' ') == login->username.npos) return Error{Reason::InvalidReply};
    const json body{{"Username", login->username}, {"Pw", login->password}};
    return anonymous(target.server, "/Users/AuthenticateByName", cancel, Method::Post, body);
  }
  if (!target.quickConnect || !show) return Error{Reason::InvalidReply};
  return quickConnect(target.server, show, cancel);
}

std::optional<Error> accept(MovieTvServer& server, const json& result) {
  const auto& user = member(result, "User");
  if (text(result, "ServerId") != server.machineId || text(user, "ServerId") != server.machineId)
    return Error{Reason::WrongServer};
  auto& credentials = server.credentials;
  credentials.userId = text(user, "Id");
  credentials.token = text(result, "AccessToken");
  const auto at = jellyfin::directOrigin(server);
  if (!at || !jellyfin::authorizedOrigin(server, *at)) return Error{Reason::InvalidReply};
  const auto& session = member(result, "SessionInfo");
  if ((session.contains("DeviceId") && text(session, "DeviceId") != credentials.deviceId) ||
      (session.contains("UserId") && text(session, "UserId") != credentials.userId) ||
      (session.contains("ServerId") && text(session, "ServerId") != server.machineId))
    return Error{Reason::WrongServer};
  return {};
}

}  // namespace

MovieTvResult<MovieTvClient::Checked> JellyfinClient::inspect(
    const Found& target, const std::string& unverifiedHost, Cancel cancel) const {
  MovieTvServer server;
  server.service = service().id;
  server.typed = address(target.base);
  server.unverifiedHost = unverifiedHost;
  server.machineId = target.machineId;
  if (auto error = jellyfin::identify(server, cancel)) return *error;
  auto enabled = anonymous(server, "/QuickConnect/Enabled", cancel);
  if (cancel) return Error{Reason::Unreachable};
  const auto* flag = std::get_if<json>(&enabled);
  return Checked{std::move(server), flag && *flag == true};
}

MovieTvResult<MovieTvClient::Candidates> JellyfinClient::signInAt(
    Checked target, const MovieTvLogin::Credentials& credentials, ShowCode show, Cancel cancel) const {
  auto& server = target.server;
  if (server.service != service().id || !jellyfin::identifier(server.machineId) ||
      !jellyfin::identifier(server.credentials.deviceId) || !server.credentials.token.empty())
    return Error{Reason::InvalidAddress};
  if (auto error = jellyfin::identify(server, cancel)) return *error;
  auto result = authenticate(target, credentials, show, cancel);
  if (auto* error = std::get_if<Error>(&result)) return *error;
  const auto& reply = std::get<json>(result);
  if (auto error = accept(server, reply)) return *error;
  const auto name = text(member(reply, "User"), "Name");
  if (validMovieTvLoginName(name)) server.loginName = name;
  else if (const auto* login = std::get_if<MovieTvLogin::Password>(&credentials);
           login && validMovieTvLoginName(login->username))
    server.loginName = login->username;
  Candidates candidates;
  candidates.push_back(std::move(server));
  return candidates;
}
