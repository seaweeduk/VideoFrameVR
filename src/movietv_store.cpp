// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_store.h"

#include "app_dirs.h"
#include "file_util.h"
#include "server_http.h"
#include "server_json.h"
#include "skip_mode.h"

#include <glib.h>
#include <sys/stat.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>

static bool singleLine(const std::string& text, size_t limit) {
  if (text.size() > limit || !validUtf8(text)) return false;
  for (const char* p = text.c_str(); *p; p = g_utf8_next_char(p)) {
    const auto c = g_utf8_get_char(p);
    if (c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0x2028 || c == 0x2029) return false;
  }
  return true;
}

bool validMovieTvLoginName(const std::string& text) {
  return singleLine(text, 1024) && text.find_first_not_of(' ') != text.npos;
}

std::optional<std::string> parseMovieTvAlias(const std::string& text) {
  if (!singleLine(text, 256)) return std::nullopt;
  const auto first = text.find_first_not_of(' ');
  if (first == std::string::npos) return std::string{};
  return text.substr(first, text.find_last_not_of(' ') - first + 1);
}

namespace {

using namespace server_json;
using Mode = MovieTvServer::Mode;
using Route = MovieTvRoute;

std::filesystem::path file() { return configDir() / "movietv_servers.json"; }

bool validId(const std::string& id) {
  return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

const char* routeName(Route route) {
  switch (route) {
    case Route::Lan: return "lan";
    case Route::Remote: return "remote";
    case Route::Relay: return "relay";
  }
  return "";
}

bool linked(const MovieTvServer& s) {
  return s.service == "plex" && s.typed.empty() && !s.addresses.empty() &&
         !s.credentials.token.empty() && s.shared == !s.credentials.grantBinding.empty();
}

bool readAddresses(const json& j, MovieTvServer& s) {
  const auto& addresses = array(j, "addresses");
  if (!s.typed.empty()) {
    const auto host = server_http::host(s.typed);
    return addresses.empty() && !host.empty() && (s.unverifiedHost.empty() || s.unverifiedHost == host);
  }
  if (addresses.empty() || !s.unverifiedHost.empty()) return false;
  for (const auto& address : addresses) {
    const auto base = text(address, "base"), route = text(address, "route");
    if (server_http::host(base).empty()) return false;
    Route kind;
    if (route == "lan") kind = Route::Lan;
    else if (route == "remote") kind = Route::Remote;
    else if (route == "relay") kind = Route::Relay;
    else return false;
    const auto ip = text(address, "advertisedIp");
    if (kind == Route::Relay && !ip.empty()) return false;
    s.addresses.push_back({base, kind, ip});
  }
  return true;
}

MovieTvServer readServer(const json& j) {
  MovieTvServer s;
  s.id = text(j, "id");
  s.service = text(j, "kind");
  s.machineId = text(j, "machine");
  s.name = text(j, "name");
  if (auto alias = parseMovieTvAlias(text(j, "alias"))) s.alias = *alias;
  if (auto name = text(j, "loginName"); validMovieTvLoginName(name)) s.loginName = std::move(name);
  s.credentials = {text(j, "user"), text(j, "device"), text(j, "token"), text(j, "grantBinding")};
  s.enabled = flag(j, "enabled");
  s.shared = flag(j, "shared");
  const std::string mode = text(j, "mode");
  if (mode == "direct") s.mode = Mode::Direct;
  if (mode == "relay") s.mode = Mode::Relay;
  s.typed = text(j, "typed");
  s.unverifiedHost = text(j, "unverifiedHost");
  if (!readAddresses(j, s)) {
    // Keep the record and its settings for a new sign-in. Never guess the
    // route of an unclassified address or reuse a partial list of offers.
    s.addresses.clear();
    s.typed.clear();
    s.unverifiedHost.clear();
    s.credentials.token.clear();
    s.credentials.grantBinding.clear();
  } else if (linked(s)) {
    auto token = text(j, "plexAccount");
    if (!token.empty()) s.credentials.plexAccount = std::make_shared<const std::string>(std::move(token));
  }
  const auto cap = j.find("qualityCap");
  if (cap != j.end() && cap->is_number_unsigned() && cap->get<uint64_t>() <= kMaxStreamKbps)
    s.preferences.capKbps = cap->get<int>();
  if (auto quality = streamQualityFromName(text(j, "quality"))) s.preferences.quality = *quality;
  parseSkipMode(text(j, "skipIntro"), s.skip.intro);
  parseSkipMode(text(j, "skipCredits"), s.skip.credits);
  s.skip.creditsSeen = flag(j, "creditsSeen");
  return s;
}

json writeServer(const MovieTvServer& s) {
  json addresses = json::array();
  for (const auto& at : s.addresses)
    addresses.push_back({{"base", at.base}, {"route", routeName(at.route)}, {"advertisedIp", at.advertisedIp}});
  const char* mode = "local";
  switch (s.mode) {
    case Mode::Local: break;
    case Mode::Direct: mode = "direct"; break;
    case Mode::Relay: mode = "relay"; break;
  }
  json j = {{"id", s.id}, {"kind", s.service}, {"machine", s.machineId}, {"name", s.name},
          {"user", s.credentials.userId}, {"device", s.credentials.deviceId}, {"token", s.credentials.token},
          {"grantBinding", s.credentials.grantBinding}, {"shared", s.shared},
          {"enabled", s.enabled}, {"mode", mode}, {"addresses", std::move(addresses)}, {"typed", s.typed},
          {"unverifiedHost", s.unverifiedHost}, {"qualityCap", s.preferences.capKbps},
          {"quality", streamQualityName(s.preferences.quality)},
          {"skipIntro", skipModeName(s.skip.intro)}, {"skipCredits", skipModeName(s.skip.credits)}};
  if (linked(s) && s.credentials.plexAccount) j["plexAccount"] = *s.credentials.plexAccount;
  if (!s.alias.empty()) j["alias"] = s.alias;
  if (!s.loginName.empty()) j["loginName"] = s.loginName;
  if (s.skip.creditsSeen) j["creditsSeen"] = true;
  return j;
}

bool writeStore(const MovieTvStore& store) {
  json j = {{"device", store.device}, {"servers", json::array()}};
  for (const auto& s : store.servers) j["servers"].push_back(writeServer(s));
  const auto path = file();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  return !ec && chmod(path.parent_path().c_str(), 0700) == 0 &&
         replaceFile(path, j.dump(2, ' ', false, json::error_handler_t::replace) + '\n', true);
}

}  // namespace

std::string MovieTvStore::newId() {
  std::random_device random;
  char hex[33];
  for (int i = 0; i < 4; ++i) std::snprintf(hex + 8 * i, 9, "%08x", static_cast<unsigned>(random()));
  return hex;
}

MovieTvStore MovieTvStore::load() {
  MovieTvStore store;
  std::ifstream in(file());
  const auto j = json::parse(in, nullptr, false);
  store.device = text(j, "device");
  if (!validId(store.device)) store.device = newId();
  std::set<std::string> ids;
  for (const auto& record : array(j, "servers")) {
    auto s = readServer(record);
    if (!validId(s.id) || s.machineId.empty() || s.credentials.userId.empty() ||
        s.service.empty() || !ids.insert(s.id).second) continue;
    store.servers.push_back(std::move(s));
  }
  return store;
}

std::future<bool> MovieTvStore::save() const {
  auto done = std::make_shared<std::promise<bool>>();
  queueConfigWork([store = *this, done] { done->set_value(writeStore(store)); });
  return done->get_future();
}
