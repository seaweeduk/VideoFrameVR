// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Copyright © 2026 seaweeduk
#include "plex_client.h"

#include "movietv_client.h"
#include "movietv_subtitles.h"
#include "platform.h"
#include "plex_browse.h"
#include "plex_connections.h"
#include "plex_delete.h"
#include "plex_direct.h"
#include "plex_discovery.h"
#include "plex_filters.h"
#include "plex_lists.h"
#include "plex_preview.h"
#include "plex_transcode.h"
#include "plex_home.h"
#include "plex_request.h"
#include "server_http.h"
#include "whats_new.h"

#include <glib.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <string_view>
#include <thread>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Error = MovieTvError;
using Reason = Error::Reason;
using Candidates = MovieTvClient::Candidates;
using Cancel = const std::atomic<bool>&;
using Search = SubtitleSearch;
using server_json::array;
using plex::identifier;
using plex::validToken;
using server_json::flag;
using server_json::json;
using server_json::member;
using server_json::text;

constexpr char kMinimum[] = "1.43.3.10861";
constexpr char kResources[] = "/api/v2/resources?includeHttps=1&includeRelay=1&includeIPv6=1";

bool serverVersion(const std::string& version) {
  if (version.empty() || version.size() > 128) return false;
  const auto build = version.substr(0, version.find('-'));
  return !build.empty() && build.front() != '.' && build.back() != '.' &&
         build.find("..") == build.npos && build.find_first_not_of("0123456789.") == build.npos &&
         std::count(build.begin(), build.end(), '.') == 3;
}

size_t append(char* data, size_t size, size_t count, void* to) {
  auto& body = *static_cast<std::string*>(to);
  const size_t bytes = size * count;
  if (bytes > 8 * 1024 * 1024 - body.size()) return 0;
  body.append(data, bytes);
  return bytes;
}

server_http::Candidate candidate(const MovieTvOrigin& origin, const std::string& device,
                                 const std::string& platform, const std::string& accept) {
  return {origin.base, {"Accept: " + accept, "X-Plex-Client-Identifier: " + device,
                        std::string("X-Plex-Product: ") + kAppTitle, "X-Plex-Version: " VIDEOFRAMEVR_VERSION,
                        "X-Plex-Device: Linux", "X-Plex-Platform: " + platform,
                        "Accept-Language: en"},  // or each track's language is named in that language
          origin.resolveIp};
}

// One worker operation, always on one address.
class Requests {
 public:
  static constexpr long kTimeoutMs = 8000;
  enum class Method { Get, Post, Put, TypedOwner, Title, OfflineStop, AnonymousSections, DeleteCheck, DeleteMedia,
                      SubtitleGet, SubtitlePick };
  Requests(const std::string& device, Cancel cancel) : cancel_(cancel), cloud_(true) {
    at_.push_back(candidate({"https://plex.tv", MovieTvRoute::Remote, {}}, device, "Linux", "application/json"));
  }

  Requests(const MovieTvServer& server, Cancel cancel, const MovieTvOrigin& origin)
      : cancel_(cancel), unverified_(server.unverifiedHost), typed_(!server.typed.empty()) {
    at_.push_back(candidate(origin, server.credentials.deviceId, "Linux", "application/json"));
  }

  Requests(const MovieTvServer& server, const MovieTvOrigin& origin, Cancel cancel,
           const std::string& platform = "Linux", const std::vector<std::string>& extra = {},
           const std::string& accept = "application/json")
      : cancel_(cancel), unverified_(server.unverifiedHost), typed_(!server.typed.empty()) {
    if (auto at = plex::authorizedOrigin(server, origin, platform, accept)) {
      at->headers.insert(at->headers.end(), extra.begin(), extra.end());
      at_.push_back(std::move(*at));
    }
  }

  void authorize(const std::string& token) {
    at_.front().headers.push_back("X-Plex-Token: " + token);
  }

  MovieTvResult<std::string> fetch(const std::string& path, Method method = Method::Get,
                                   long timeoutMs = kTimeoutMs) {
    // An operation that starts with anything but a plain read doesn't share
    // the job's connection.
    if (!curl_) curl_ = method == Method::Get || method == Method::Title
        ? server_http::handle() : server_http::Handle(curl_easy_init(), curl_easy_cleanup);
    return fetchOn(curl_.get(), path, method, timeoutMs);
  }

  MovieTvResult<std::string> fetchOn(CURL* curl, const std::string& path, Method method = Method::Get,
                                     long timeoutMs = kTimeoutMs) {
    std::string body;
    if (at_.empty()) return Error{Reason::InvalidAddress};
    if (!curl || cancel_) return Error{Reason::Unreachable};
    curl_easy_reset(curl);
    const bool pick = method == Method::SubtitlePick;
    if (method == Method::Post || method == Method::Put || method == Method::OfflineStop || pick)
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
    if ((method == Method::Put || pick) && curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT") != CURLE_OK)
      return Error{Reason::InvalidReply};
    if (pick && curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1)) != CURLE_OK)
      return Error{Reason::InvalidReply};
    // A fresh handle and HTTP/1.1 avoid replay on a reused connection or
    // a refused multiplexed stream. No body, redirects or second address.
    const bool deleting = method == Method::DeleteMedia;
    const bool checking = method == Method::DeleteCheck || method == Method::AnonymousSections;
    if (deleting && (at_.size() != 1 ||
                     curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1)) != CURLE_OK ||
                     curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE") != CURLE_OK))
      return Error{Reason::DeleteDenied};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, path == "/identity" ? 1500L : 3500L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeoutMs);
    const auto until = Clock::now() + (timeoutMs < kTimeoutMs ? std::chrono::milliseconds(timeoutMs) : 20s);
    const server_http::Request request{path, [&] { body.clear(); },
                                       [&] { return cancel_ || Clock::now() >= until; }, unverified_,
                                       !cloud_ && method != Method::OfflineStop && !checking && !deleting &&
                                           !pick && method != Method::SubtitleGet};
    const auto result = server_http::perform(curl, at_, request);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, nullptr);
    if (method == Method::AnonymousSections) {
      if (result.code == CURLE_OK && result.status == 401) return std::string{};
      if (result.code != CURLE_OK || result.status >= 500 || result.status == 408)
        return Error{Reason::InvalidReply};
      return Error{Reason::PlaybackDenied};
    }
    if (deleting && result.code != CURLE_OK) return Error{Reason::DeleteUnknown};
    if (deleting || checking) {
      if (result.status == 401 && path == "/myplex/account") return Error{Reason::Refused};
      if (result.status == 401 || result.status == 403 || (deleting && result.status == 400))
        return Error{Reason::DeleteDenied};
      if (result.status == 404 || result.status == 410) return Error{Reason::DeleteChanged};
      if (deleting) {
        if (result.status != 200) return Error{Reason::DeleteUnknown};
        if (!body.empty() && !flag(json::parse(body, nullptr, false), "success")) return Error{Reason::DeleteUnknown};
        return body;
      }
      if (result.code == CURLE_OK && result.status != 200) return Error{Reason::InvalidReply};
    }
    if (cancel_) return Error{Reason::Unreachable};
    if (result.code == CURLE_PEER_FAILED_VERIFICATION || result.code == CURLE_SSL_ISSUER_ERROR)
      return Error{Reason::Certificate, typed_ ? server_http::host(at_[result.candidate].base)
                                               : plexClient().service().name};
    if (result.status == 401) return Error{path == "/identity" ? Reason::PlaybackDenied : Reason::Refused};
    if (result.status == 403 && method == Method::TypedOwner) return Error{Reason::UseLink};
    if (result.status == 402 || result.status == 403) return Error{Reason::PlaybackDenied};
    if (method == Method::Title && (result.status == 404 || result.status == 410))
      return Error{Reason::NoVersions};
    if (result.code == CURLE_WRITE_ERROR || result.elsewhere) return Error{Reason::InvalidReply};
    if (result.code != CURLE_OK) return Error{Reason::Unreachable};
    if ((result.status == 404 || result.status == 410) &&
        (path.rfind("/api/v2/pins/", 0) == 0 || path.rfind("/video/:/transcode/universal/stop?", 0) == 0))
      return Error{Reason::Expired};
    if ((result.status == 400 || result.status == 404) && path.rfind("/library/parts/", 0) == 0)
      return Error{Reason::TrackUnavailable};
    if (result.status >= 500 || result.status == 408) return Error{Reason::Unreachable};
    if (result.status < 200 || result.status >= 300) return Error{Reason::InvalidReply};
    return body;
  }

  MovieTvResult<json> read(const std::string& path, Method method = Method::Get, long timeoutMs = kTimeoutMs) {
    auto reply = fetch(path, method, timeoutMs);
    if (auto* error = std::get_if<Error>(&reply)) return *error;
    auto data = json::parse(std::get<std::string>(reply), nullptr, false);
    if (!data.is_object() && !data.is_array()) return Error{Reason::InvalidReply};
    return data;
  }

 private:
  Cancel cancel_;
  std::string unverified_;
  bool typed_ = false;  // Only a manual entry may show the host for a certificate exception.
  bool cloud_ = false;  // The account credential never follows a redirect, even within plex.tv.
  std::vector<server_http::Candidate> at_;
  server_http::Handle curl_{nullptr, curl_easy_cleanup};
};

bool fullViewer(const json& viewer) {
  return viewer.contains("restricted") && viewer.at("restricted") == false &&
         (!viewer.contains("anonymous") || viewer.at("anonymous") == false);
}

// A new link passes its approved PIN. A later lookup has only the token.
MovieTvResult<Candidates> resources(Requests& requests, const std::string& device, const json& pin) {
  const auto token = text(pin, "authToken");
  if (!validToken(token)) return Error{Reason::InvalidReply};
  requests.authorize(token);
  auto reply = requests.read(kResources);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& list = std::get<json>(reply);
  if (!list.is_array()) return Error{Reason::InvalidReply};
  json viewer;
  const auto shared = [](const auto& row) { return row.contains("owned") && row.at("owned") == false; };
  if (std::any_of(list.begin(), list.end(), shared)) {
    auto result = requests.read("/api/v2/user");
    if (auto* user = std::get_if<json>(&result)) viewer = std::move(*user);
    else if (std::get<Error>(result).reason == Reason::Refused) return std::get<Error>(result);
  }
  if (pin.contains("userId") && (!viewer.contains("id") || pin.at("userId") != viewer.at("id")))
    viewer = {};
  auto servers = plex::linkedServers(list, device, token, viewer);
  if (servers.empty()) return Error{Reason::NoServers};
  // The chooser is transient. Only the verified selection enters the store.
  const auto account = std::make_shared<const std::string>(token);
  const bool full = fullViewer(viewer);
  for (auto& server : servers)
    if (!server.shared || full) server.credentials.plexAccount = account;
  return servers;
}

MovieTvResult<Candidates> link(const std::string& device, const MovieTvClient::ShowCode& show, Cancel cancel) {
  Requests requests(device, cancel);
  auto created = requests.read("/api/v2/pins?strong=false", Requests::Method::Post);
  if (auto* error = std::get_if<Error>(&created)) return *error;
  const auto& pin = std::get<json>(created);
  const auto code = text(pin, "code");
  const auto id = pin.find("id");
  if (id == pin.end() || !id->is_number_integer() || *id <= 0 || !identifier(code) || code.size() > 16)
    return Error{Reason::InvalidReply};
  const auto path = "/api/v2/pins/" + id->dump();
  const auto seconds = std::clamp(server_json::number<int>(pin, "expiresIn", 900), 0, 900);
  const auto expiry = Clock::now() + std::chrono::seconds(seconds);
  if (!seconds) return Error{Reason::Expired};
  if (show && !cancel) show(code);
  while (!cancel) {
    const auto next = std::min(expiry, Clock::now() + 2s);
    while (!cancel && Clock::now() < next) std::this_thread::sleep_for(50ms);
    if (cancel) break;
    if (Clock::now() >= expiry) return Error{Reason::Expired};
    auto poll = requests.read(path);
    if (auto* error = std::get_if<Error>(&poll)) return *error;
    const auto& status = std::get<json>(poll);
    const auto polledId = status.find("id");
    if (polledId == status.end() || *polledId != *id) return Error{Reason::InvalidReply};
    if (text(status, "authToken").empty()) continue;
    return resources(requests, device, status);
  }
  return Error{Reason::Unreachable};
}

// The server permits only its owner's own token on /myplex/account.
// This works for a typed token without sending it to plex.tv. Keep the
// same identity on a new token or address, without storing the email.
struct Owner {
  std::string user;
  bool subscribed;
};

MovieTvResult<Owner> account(Requests& requests, Requests::Method method = Requests::Method::Get) {
  auto reply = requests.read("/myplex/account", method);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& owner = member(std::get<json>(reply), "MyPlex");
  auto name = text(owner, "username");
  if (name.empty() || name.size() > 512 || name.find('\0') != name.npos) return Error{Reason::InvalidReply};
  // The server's own sign-in state is not a refusal of this user's grant.
  if (text(owner, "signInState") != "ok") return Error{Reason::InvalidReply};
  for (auto& c : name) c = g_ascii_tolower(c);
  return Owner{plex::digest(name), flag(owner, "subscriptionActive")};
}

bool claimed(const json& info) {
  return flag(info, "claimed") || plex::id(info, "claimed") == "1";
}

// Shared downloads require the viewer's Plex Pass in addition to the library
// permission. Never infer it from a streaming subscription or an owner's
// features. The older free-account exception needs facts we don't have.
bool viewerPass(const json& viewer) {
  if (!fullViewer(viewer)) return false;
  const auto& subscription = member(viewer, "subscription");
  if (!flag(subscription, "active") || text(subscription, "status") != "Active") return false;
  const auto& roles = server_json::array(viewer, "roles");
  return std::all_of(roles.begin(), roles.end(), [](const auto& role) { return role.is_string(); }) &&
         std::count(roles.begin(), roles.end(), "plexpass") == 1;
}

// A rejected cloud credential retires only that credential. A failed
// cloud lookup must not disconnect a working media server.
Error cloudFailure(const Error& failure) {
  if (failure.reason == Reason::Refused) return Error{Reason::WrongAccount};
  if (failure.reason == Reason::PlaybackDenied) return failure;
  return Error{Reason::InvalidReply};
}

std::optional<Error> sharedPermission(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const json& info, Requests& anonymous, Cancel cancel) {
  const auto& grant = server.credentials;
  if (!server.shared || origin.route == MovieTvRoute::Relay || !claimed(info) || !grant.plexAccount)
    return Error{Reason::PlaybackDenied};
  const auto& token = *grant.plexAccount;
  if (!validToken(token) || token == grant.token) return Error{Reason::WrongAccount};
  Requests cloud(grant.deviceId, cancel);
  cloud.authorize(token);
  auto user = cloud.read("/api/v2/user");
  if (auto* error = std::get_if<Error>(&user)) return cloudFailure(*error);
  const auto& viewer = std::get<json>(user);
  if (plex::viewerId(token, viewer) != grant.userId) return Error{Reason::WrongAccount};
  if (!viewerPass(viewer) || !plex::permitsDownload(viewer)) return Error{Reason::PlaybackDenied};

  auto reply = cloud.read(kResources);
  if (auto* error = std::get_if<Error>(&reply)) return cloudFailure(*error);
  const auto& list = std::get<json>(reply);
  if (!list.is_array()) return Error{Reason::InvalidReply};
  for (const auto& row : list)
    if (text(row, "clientIdentifier") == server.machineId && !plex::permitsDownload(row))
      return Error{Reason::PlaybackDenied};
  for (auto& fresh : plex::linkedServers(list, grant.deviceId, token, viewer)) {
    if (!fresh.shared || fresh.machineId != server.machineId || fresh.credentials.token != grant.token ||
        fresh.credentials.grantBinding != grant.grantBinding) continue;
    fresh.mode = server.mode;
    if (!plex::authorizedOrigin(fresh, origin, "Linux", "application/json")) break;
    // A network which grants anonymous library access could present the
    // owner's permissions instead of the viewer's. Require an actual 401.
    auto check = anonymous.fetch("/library/sections", Requests::Method::AnonymousSections);
    if (auto* error = std::get_if<Error>(&check)) return *error;
    return {};
  }
  return Error{Reason::PlaybackDenied};
}

MovieTvResult<json> identity(Requests& requests, const std::string& expected,
                             Requests::Method method = Requests::Method::Get) {
  auto reply = requests.read("/identity", method);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& info = member(std::get<json>(reply), "MediaContainer");
  const auto machine = text(info, "machineIdentifier");
  if (!identifier(machine) || (!expected.empty() && machine != expected)) return Error{Reason::WrongServer};
  const auto version = text(info, "version");
  if (!serverVersion(version)) return Error{Reason::InvalidReply};
  if (compareVersions(version, kMinimum) < 0) return Error{Reason::TooOld, kMinimum};
  return info;
}

// PMS sends parallel CSV strings. Some API descriptions use arrays of strings.
std::vector<int> presetColumn(const json& provider, const char* key) {
  constexpr size_t maxRows = 32;
  std::vector<int> values;
  const auto add = [&](std::string_view part) {
    if (values.size() == maxRows || part.empty() || part.size() > 7) return false;
    int n = 0;
    const auto end = part.data() + part.size();
    const auto parsed = std::from_chars(part.data(), end, n);
    if (parsed.ec != std::errc() || parsed.ptr != end || n < 0) return false;
    values.push_back(n);
    return true;
  };
  const auto column = provider.find(key);
  if (column == provider.end()) return {};
  if (column->is_string()) {
    std::string_view csv = column->get_ref<const std::string&>();
    if (csv.size() > maxRows * 8) return {};
    for (;;) {
      const auto comma = csv.find(',');
      if (!add(csv.substr(0, comma))) return {};
      if (comma == csv.npos) break;
      csv.remove_prefix(comma + 1);
    }
  } else if (column->is_array()) {
    for (const auto& entry : *column)
      if (!entry.is_string() || !add(entry.get_ref<const std::string&>())) return {};
  }
  return values;
}

const StreamPresets kPmsSuggestions = {
    StreamQuality::preset(1080, 20000), StreamQuality::preset(1080, 12000), StreamQuality::preset(1080, 10000),
    StreamQuality::preset(1080, 8000), StreamQuality::preset(720, 4000), StreamQuality::preset(720, 3000),
    StreamQuality::preset(768, 2000), StreamQuality::preset(480, 1500), StreamQuality::preset(320, 720),
    StreamQuality::preset(240, 320), StreamQuality::preset(160, 208), StreamQuality::preset(128, 96),
    StreamQuality::preset(128, 64)};

// Plex Web uses different picture ceilings for two rates in the standard list.
const StreamPresets kPlexDefaults = [] {
  auto result = kPmsSuggestions;
  for (auto& q : result) {
    if (q.kbps == 2000) q.lines = 720;
    if (q.kbps == 720) q.lines = 328;
  }
  return result;
}();

std::optional<StreamPresets> videoPresets(const json& provider) {
  const auto enabled = provider.find("transcoderVideo");
  if (enabled != provider.end() && *enabled == false) return StreamPresets{};
  const auto rates = presetColumn(provider, "transcoderVideoBitrates");
  const auto lines = presetColumn(provider, "transcoderVideoResolutions");
  if (rates.empty() || rates.size() != lines.size()) return {};
  if (provider.contains("transcoderVideoQualities") &&
      presetColumn(provider, "transcoderVideoQualities").size() != rates.size()) return {};
  StreamPresets result;
  for (size_t i = 0; i < rates.size(); ++i) {
    const auto q = StreamQuality::preset(lines[i], rates[i]);
    if (!q.lines || !q.valid()) return {};
    if (std::find(result.begin(), result.end(), q) == result.end()) result.push_back(q);
  }
  std::stable_sort(result.begin(), result.end(), [](auto a, auto b) { return a.kbps > b.kbps; });
  if (result == kPmsSuggestions) return kPlexDefaults;
  return result;
}

MovieTvResult<MovieTvHome> loadHome(Requests& requests, MovieTvClient::Ready* ready = nullptr,
                                    bool canDownload = false) {
  auto sections = requests.read("/library/sections");
  if (auto* error = std::get_if<Error>(&sections)) return *error;
  auto hubs = requests.read("/hubs?count=24");
  if (auto* error = std::get_if<Error>(&hubs)) return *error;
  const auto& libraries = member(std::get<json>(sections), "MediaContainer");
  const auto& shelves = member(std::get<json>(hubs), "MediaContainer");
  auto valid = [](const json& container, const char* rows) {
    const auto it = container.find(rows);
    return it != container.end() ? it->is_array() : server_json::number<int>(container, "size", -1) == 0;
  };
  if (!valid(libraries, "Directory") || !valid(shelves, "Hub")) return Error{Reason::InvalidReply};
  if (ready) {
    // Reuse the download check on connect. A presets-only lookup is optional
    // and shouldn't hold up browsing for the full download check timeout.
    ready->server.presets.reset();
    auto reply = requests.read("/media/providers", Requests::Method::Get, canDownload ? Requests::kTimeoutMs : 1000L);
    if (const auto* data = std::get_if<json>(&reply)) {
      const auto& providers = member(*data, "MediaContainer");
      ready->server.presets = videoPresets(providers);
      ready->origin.ownerDeletion = !ready->server.shared && flag(providers, "allowMediaDeletion");
      if (canDownload) ready->downloadSections = plex::downloadSections(libraries, providers, ready->server.shared);
    } else if (canDownload) {
      const auto& error = std::get<Error>(reply);
      if (error.reason == Reason::Refused) return error;
      if (ready->server.shared && error.reason != Reason::PlaybackDenied) ready->retryDownloadCheck = true;
    }
  }
  return plex::home(libraries, shelves);
}

std::optional<Error> write(const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& path,
                           Requests::Method method, Cancel cancel) {
  Requests requests(server, origin, cancel);
  auto result = requests.fetch(path, method);
  if (auto* error = std::get_if<Error>(&result)) return *error;
  return {};
}

Search::Error subtitleError(const Error& error) {
  if (error.reason == Reason::PlaybackDenied || error.reason == Reason::Refused) return Search::Error::Denied;
  return Search::Error::Failed;
}

// Plex reports three-letter stream languages but searches with a language tag.
std::string subtitleLanguage(const std::string& code) {
  if (code == "eng") return "en";
  if (code == "deu" || code == "ger") return "de";
  if (code == "spa") return "es";
  if (code == "por") return "pt";
  if (code == "fra" || code == "fre") return "fr";
  if (code == "zho" || code == "chi") return "zh";
  if (code == "jpn") return "ja";
  return code;
}

// The search key authorizes a pick, not a file read. Only a fresh selection
// on the playing part can supply the stream id for the download.
Search::Result<std::string> selectedSubtitle(const json& data, const MovieTvPlay& play,
                                             const MovieTvPart& part, const SubtitleHit& hit) {
  const auto& rows = array(member(data, "MediaContainer"), "Metadata");
  if (rows.size() != 1 || plex::id(rows.front(), "ratingKey") != play.item) return Search::Error::Expired;
  const auto& media = array(rows.front(), "Media");
  if (media.size() != 1 || plex::id(media.front(), "id") != play.version) return Search::Error::Expired;
  const auto& parts = array(media.front(), "Part");
  if (parts.size() != 1 || plex::id(parts.front(), "id") != part.id) return Search::Error::Expired;
  std::string id;
  for (const auto& row : array(parts.front(), "Stream")) {
    if (server_json::number<int>(row, "streamType") != 3 || !flag(row, "selected") ||
        text(row, "sourceKey") != hit.sourceKey) continue;
    if (!id.empty() || text(row, "languageCode") != hit.language || text(row, "codec") != hit.codec)
      return Search::Error::Failed;
    id = plex::id(row, "id");
    if (id.empty() || text(row, "key") != "/library/streams/" + id) return Search::Error::Failed;
  }
  return id;
}

class PlexClient final : public MovieTvClient {
 public:
  StreamPresets presets(const MovieTvServer& server) const override {
    return server.presets.value_or(kPlexDefaults);
  }

  const MovieTvService& service() const override {
    static const MovieTvService plex = [] {
      MovieTvService service{"plex", "Plex"};
      auto& a = service.abilities;
      a.linkSite = "plex.tv/link";
      a.discovery = true;
      a.addressToken = a.ratings = a.watched = true;
      a.collections = a.playlists = a.letterIndex = true;
      a.segments = a.seekImages = a.downloads = a.streamQuality = true;
      a.connectionModes = true;
      a.relayKbps = 2000;
      a.deletion = true;
      a.subtitles = MovieTvAbilities::Subtitles::ViewerSelection;
      a.directFallbackOnly = true;
      return service;
    }();
    return plex;
  }

  MovieTvResult<std::vector<Found>> discover(Cancel cancel) const override {
    return plex::discover(cancel);
  }

  MovieTvResult<Candidates> signIn(const MovieTvLogin& login, const std::string& device, ShowCode show,
                                   Cancel cancel) const override {
    if (!identifier(device) || login.service != service().id) return Error{Reason::InvalidAddress};
    if (auto* token = std::get_if<MovieTvLogin::Token>(&login.method)) return plex::typedServer(*token, device);
    if (!std::holds_alternative<MovieTvLogin::Link>(login.method)) return Error{Reason::InvalidAddress};
    return link(device, show, cancel);
  }

  MovieTvResult<Ready> connect(MovieTvServer server, Cancel cancel) const override {
    auto& credentials = server.credentials;
    auto options = plex::attempts(server);
    if (auto* error = std::get_if<Error>(&options)) return *error;
    const auto& origins = std::get<plex::Attempts>(options);
    auto origin = origins.front();
    if (origins.size() > 1) {
      auto found = plex::nearest(origins, server.machineId, cancel);
      if (!found) return Error{Reason::Unreachable};
      origin = std::move(*found);
    }
    // The check is repeated on the chosen address before it gets the grant.
    Requests requests(server, cancel, origin);
    auto checked = identity(requests, server.machineId);
    if (auto* error = std::get_if<Error>(&checked)) return *error;
    const auto& info = std::get<json>(checked);

    bool canDownload = false;
    bool retryDownloadCheck = false;
    if (server.shared && origin.route != MovieTvRoute::Relay) {
      auto failure = sharedPermission(server, origin, info, requests, cancel);
      if (failure && failure->reason == Reason::WrongAccount) credentials.plexAccount.reset();
      retryDownloadCheck = failure && failure->reason == Reason::InvalidReply;
      canDownload = !failure;
    }
    requests.authorize(credentials.token);
    // The account endpoint is owner-only, even on a local connection.
    if (!server.shared) {
      const bool firstTyped = !server.typed.empty() && credentials.userId.empty();
      auto user = account(requests, firstTyped ? Requests::Method::TypedOwner : Requests::Method::Get);
      if (auto* error = std::get_if<Error>(&user)) return *error;
      const auto& owner = std::get<Owner>(user);
      if (!credentials.userId.empty() && credentials.userId != owner.user) return Error{Reason::Refused};
      credentials.userId = owner.user;
      canDownload = owner.subscribed && origin.route != MovieTvRoute::Relay;
    }
    server.machineId = text(info, "machineIdentifier");
    if (auto name = text(info, "friendlyName"); !name.empty()) server.name = std::move(name);
    Ready ready{std::move(server), origin};
    ready.retryDownloadCheck = retryDownloadCheck;
    auto home = loadHome(requests, &ready, canDownload);
    if (auto* error = std::get_if<Error>(&home)) return *error;
    if (cancel) return Error{Reason::Unreachable};
    ready.home = std::get<MovieTvHome>(std::move(home));
    ready.origin.ownerDeletion = ready.origin.ownerDeletion && claimed(info);
    return ready;
  }

  MovieTvResult<std::vector<MovieTvEndpoint>> currentAddresses(const MovieTvServer& server,
                                                               Cancel cancel) const override {
    const auto& grant = server.credentials;
    if (!server.typed.empty() || !grant.plexAccount) return std::vector<MovieTvEndpoint>{};
    Requests requests(grant.deviceId, cancel);
    auto reply = resources(requests, grant.deviceId, {{"authToken", *grant.plexAccount}});
    if (auto* error = std::get_if<Error>(&reply)) return *error;
    for (auto& offer : std::get<Candidates>(reply))
      if (offer.machineId == server.machineId && offer.shared == server.shared &&
          (!offer.shared || offer.credentials.userId == grant.userId))
        return std::move(offer.addresses);
    return std::vector<MovieTvEndpoint>{};
  }

  MovieTvResult<MovieTvHome> home(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  Cancel cancel) const override {
    Requests requests(server, origin, cancel);
    return loadHome(requests);
  }

  MovieTvResult<MovieTvDeletePlan> prepareDelete(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                const MovieTvHome& home, const MovieTvDeleteTarget& target,
                                                Cancel cancel) const override {
    if (cancel || !plex::deleteTarget(server, origin, target) ||
        !plex::authorizedOrigin(server, origin, "Linux", "application/json")) return Error{Reason::DeleteDenied};
    constexpr auto check = Requests::Method::DeleteCheck;
    Requests requests(server, cancel, origin);
    auto checked = identity(requests, server.machineId, check);
    if (auto* error = std::get_if<Error>(&checked)) return *error;
    const auto& info = std::get<json>(checked);
    if (!claimed(info)) return Error{Reason::DeleteDenied};
    // If the network itself confers access, a successful owner lookup
    // doesn't establish that this token supplied it.
    auto anonymous = requests.fetch("/library/sections", Requests::Method::AnonymousSections);
    if (std::holds_alternative<Error>(anonymous)) return Error{Reason::DeleteDenied};
    requests.authorize(server.credentials.token);
    auto owner = account(requests, check);
    if (auto* error = std::get_if<Error>(&owner)) return *error;
    if (std::get<Owner>(owner).user != server.credentials.userId) return Error{Reason::DeleteDenied};
    auto root = requests.read("/", check);
    if (auto* error = std::get_if<Error>(&root)) return *error;
    const auto& pms = member(std::get<json>(root), "MediaContainer");
    if (text(pms, "machineIdentifier") != server.machineId) return Error{Reason::WrongServer};
    if (text(pms, "version") != text(info, "version")) return Error{Reason::DeleteChanged};
    if (!flag(pms, "allowMediaDeletion")) return Error{Reason::DeleteDenied};
    auto providers = requests.read("/media/providers", check);
    if (auto* error = std::get_if<Error>(&providers)) return *error;
    if (!flag(member(std::get<json>(providers), "MediaContainer"), "allowMediaDeletion"))
      return Error{Reason::DeleteDenied};
    auto sections = requests.read("/library/sections", check);
    if (auto* error = std::get_if<Error>(&sections)) return *error;
    auto detail = requests.read("/library/metadata/" + target.item + "?includeGuids=1", check);
    if (auto* error = std::get_if<Error>(&detail)) return *error;
    auto result = plex::deletePlan(home, target, member(std::get<json>(sections), "MediaContainer"),
                                   member(std::get<json>(detail), "MediaContainer"));
    auto* plan = std::get_if<MovieTvDeletePlan>(&result);
    if (plan && plan->item.type == MovieTvItem::Type::Episode) {
      // Plex can index the same file as two separate episode rows.
      auto season = requests.read("/library/metadata/" + plan->item.seasonId +
                                  "/children?X-Plex-Container-Start=0&X-Plex-Container-Size=256", check);
      if (auto* error = std::get_if<Error>(&season)) return *error;
      if (!plex::singleEpisode(*plan, member(std::get<json>(season), "MediaContainer")))
        return Error{Reason::DeleteChanged};
    }
    return result;
  }

  std::optional<Error> deleteItem(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const MovieTvDeleteTarget& target, Cancel cancel) const override {
    if (cancel || !plex::deleteTarget(server, origin, target)) return Error{Reason::DeleteDenied};
    return write(server, origin, "/library/metadata/" + target.item + "/media/" + target.version,
                 Requests::Method::DeleteMedia, cancel);
  }

  std::optional<Error> change(const MovieTvServer& server, const MovieTvOrigin& origin,
                              const MovieTvChange& change, Cancel cancel) const override {
    if (!plex::validId(change.item)) return Error{Reason::InvalidAddress};
    const auto query = "?key=" + change.item + "&identifier=com.plexapp.plugins.library";
    std::string path;
    if (auto* rating = std::get_if<MovieTvChange::Rating>(&change.value)) {
      const int halves = static_cast<int>(std::round(2 * rating->stars));
      path = "/:/rate" + query + "&rating=" + std::to_string(halves ? halves : -1);
    } else if (auto* mark = std::get_if<MovieTvChange::Watched>(&change.value)) {
      path = (mark->value ? "/:/scrobble" : "/:/unscrobble") + query;
    } else return Error{Reason::InvalidReply};
    return write(server, origin, path, Requests::Method::Put, cancel);
  }

  std::optional<Error> report(const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvPlay& play,
                              const PlaybackReporter::Report& event, Cancel cancel) const override {
    if (!plex::validId(play.item)) return Error{Reason::InvalidAddress};
    // Zero is a real restart and erases a saved position. Wait for a known
    // time instead. Plex counts completion itself, including at Stop.
    if (!event.position || !event.duration) return {};
    const bool stop = event.event == PlaybackReporter::Event::Stop;
    const auto state = stop ? "stopped" : event.paused ? "paused" : "playing";
    const auto ms = [](double seconds) { return std::to_string(std::llround(seconds * 1000)); };
    const auto path = "/:/timeline?key=%2Flibrary%2Fmetadata%2F" + play.item + "&ratingKey=" + play.item +
                      "&state=" + state + "&time=" + ms(event.finished ? *event.duration : *event.position) +
                      "&duration=" + ms(*event.duration);
    if (auto error = write(server, origin, path, Requests::Method::Post, cancel)) return error;
    // Plex removes a conversion that isn't read for three minutes, as in a pause
    // with the buffer full. Naming it in the report keeps it too, but Plex then
    // still lists it as playing after a change of quality.
    if (event.paused && !stop && event.target && !event.target->session.empty())
      write(server, origin, "/video/:/transcode/universal/ping?session=" + event.target->session,
            Requests::Method::Get, cancel);
    return {};
  }

  std::optional<Error> saveProgress(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvPlay& play, const MovieTvEdit& edit, Cancel cancel) const override {
    if (server.id.empty() || play.server != server.id || !plex::validId(play.item) ||
        edit.durationMs <= 0 || edit.positionMs < 0 || edit.positionMs > edit.durationMs)
      return Error{Reason::InvalidAddress};
    // A second stop can count a second view. Only the caller's fresh detail
    // read can confirm a write, even after an apparent failure.
    const auto time = edit.finished ? edit.durationMs : edit.positionMs;
    const auto path = "/:/timeline?key=%2Flibrary%2Fmetadata%2F" + play.item + "&ratingKey=" + play.item +
                      "&state=stopped&offline=1&time=" + std::to_string(time) +
                      "&duration=" + std::to_string(edit.durationMs);
    return write(server, origin, path, Requests::Method::OfflineStop, cancel);
  }

  MovieTvResult<MovieTvFile> download(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const MovieTvTitle& title, const std::string& version,
                                      const Decodes& decodes, Cancel cancel) const override {
    if (cancel || origin.route == MovieTvRoute::Relay) return Error{Reason::Unreachable};
    auto file = plex::downloadFile(server, origin, title, version, decodes);
    if (auto* error = std::get_if<Error>(&file)) return *error;

    // Even when the bytes might already exist locally, recheck this exact
    // connection, viewer and section. Never try an alternate address here.
    Requests requests(server, cancel, origin);
    auto checked = identity(requests, server.machineId);
    if (auto* error = std::get_if<Error>(&checked)) return *error;
    if (server.shared) {
      if (auto error = sharedPermission(server, origin, std::get<json>(checked), requests, cancel)) return *error;
    }
    requests.authorize(server.credentials.token);
    if (!server.shared) {
      auto user = account(requests);
      if (auto* error = std::get_if<Error>(&user)) return *error;
      const auto& owner = std::get<Owner>(user);
      if (owner.user != server.credentials.userId) return Error{Reason::Refused};
      if (!owner.subscribed) return Error{Reason::PlaybackDenied};
    }
    auto sections = requests.read("/library/sections");
    if (auto* error = std::get_if<Error>(&sections)) return *error;
    auto providers = requests.read("/media/providers");
    if (auto* error = std::get_if<Error>(&providers)) return *error;
    const auto ids = plex::downloadSections(member(std::get<json>(sections), "MediaContainer"),
                                             member(std::get<json>(providers), "MediaContainer"), server.shared);
    if (std::find(ids.begin(), ids.end(), title.item.section) == ids.end()) return Error{Reason::PlaybackDenied};
    if (cancel) return Error{Reason::Unreachable};
    return file;
  }

  MovieTvResult<MovieTvPage> page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const MovieTvHome& home, const MovieTvQuery& query,
                                  int offset, int limit, Cancel cancel) const override {
    return plex::page(server, origin, home, query, offset, limit, cancel);
  }

  MovieTvResult<std::vector<MovieTvLetter>> letters(
      const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome& home,
      const MovieTvQuery& query, MovieTvBrowse::Cancel cancel) const override {
    return plex::letters(server, origin, home, query, cancel);
  }

  MovieTvResult<std::vector<MovieTvChoice>> choices(
      const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome& home,
      const MovieTvQuery& query, const std::string& filter, MovieTvBrowse::Cancel cancel) const override {
    return plex::choices(server, origin, home, query, filter, cancel);
  }

  MovieTvResult<std::vector<MovieTvShelf>> search(
      const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvHome& home,
      const std::string& text, int limit, MovieTvBrowse::Cancel cancel) const override {
    return plex::search(server, origin, home, text, limit, cancel);
  }

  MovieTvResult<MovieTvTitle> title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvHome& home, const std::string& id, Cancel cancel) const override {
    return plex::title(server, origin, home, id, cancel);
  }

  MovieTvResult<MovieTvDelivery> negotiate(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const MovieTvTitle& title, const StreamRequest& request,
                                           const Decodes& decodes, const StreamCleanup& cleanup,
                                           Cancel cancel) const override {
    return plex::negotiate(server, origin, title, request, decodes, cleanup, cancel);
  }

  Preview preview(const MovieTvPlay& play) const override { return plex::preview(play); }

  Search::Result<Search::Hits> findSubtitles(const MovieTvServer& server, const MovieTvOrigin& origin,
                                             const MovieTvPlay& play, const MovieTvPart&,
                                             const std::string& language, Cancel cancel) const override {
    const auto code = subtitleLanguage(language);
    if (!plex::validId(play.item) || code.empty() || code.size() > 8 ||
        code.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") != code.npos)
      return Search::Error::Unavailable;
    Requests requests(server, origin, cancel);
    auto reply = requests.read("/library/metadata/" + play.item + "/subtitles?language=" + code +
                               "&hearingImpaired=0&forced=0", Requests::Method::SubtitleGet);
    if (auto* error = std::get_if<Error>(&reply)) return subtitleError(*error);
    const auto& container = member(std::get<json>(reply), "MediaContainer");
    const auto& rows = array(container, "Stream");
    if (rows.empty() && server_json::number<int>(container, "size", -1) != 0) return Search::Error::Failed;
    Search::Hits hits;
    for (const auto& row : rows) {
      const auto id = plex::id(row, "id");
      if (server_json::number<int>(row, "streamType") != 3 || id.empty() ||
          text(row, "key") != "/library/streams/" + id) continue;
      SubtitleHit hit{id, text(row, "title"), text(row, "languageCode"), text(row, "codec")};
      hit.sourceKey = text(row, "sourceKey");
      if (hit.sourceKey.empty() || hit.sourceKey.size() > 512 || hit.name.empty() ||
          subtitleLanguage(hit.language) != code.substr(0, code.find('-')) ||
          (hit.codec != "srt" && hit.codec != "ass" && hit.codec != "ssa" && hit.codec != "webvtt")) continue;
      hit.forced = flag(row, "forced");
      hit.hearingImpaired = flag(row, "hearingImpaired");
      hit.hashMatch = text(row, "perfectMatch") == "1" || flag(row, "perfectMatch");
      hits.push_back(std::move(hit));
      if (hits.size() == 32) break;
    }
    return hits;
  }

  Search::Result<SubtitleFile> fetchSubtitle(const MovieTvServer& server, const MovieTvOrigin& origin,
                                             const MovieTvPlay& play, const MovieTvPart& part,
                                             const SubtitleHit& hit, Cancel cancel) const override {
    if (cancel || !plex::validId(play.item) || !plex::validId(hit.reference) || hit.sourceKey.empty())
      return Search::Error::Expired;
    const auto path = "/library/metadata/" + play.item;
    // Never replay the viewer's PUT, even if its reply is lost.
    Requests requests(server, origin, cancel);
    auto pick = requests.fetch(path + "/subtitles?key=%2Flibrary%2Fstreams%2F" + hit.reference,
                               Requests::Method::SubtitlePick);
    if (auto* error = std::get_if<Error>(&pick)) return subtitleError(*error);
    const auto deadline = Clock::now() + 5s;
    for (auto delay : {200ms, 400ms, 800ms, 1400ms, 1800ms}) {
      const auto until = Clock::now() + delay;
      if (until >= deadline) break;
      while (!cancel && Clock::now() < until) std::this_thread::sleep_for(20ms);
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
      if (cancel || left.count() <= 0) break;
      auto detail = requests.read(path, Requests::Method::SubtitleGet, left.count());
      if (auto* error = std::get_if<Error>(&detail)) return subtitleError(*error);
      auto selected = selectedSubtitle(std::get<json>(detail), play, part, hit);
      if (auto* error = std::get_if<Search::Error>(&selected)) return *error;
      const auto& id = std::get<std::string>(selected);
      if (id.empty()) continue;
      Requests stream(server, origin, cancel, "Generic", {}, "*/*");
      auto body = stream.fetch("/library/streams/" + id, Requests::Method::SubtitleGet, 4000);
      if (auto* error = std::get_if<Error>(&body)) return subtitleError(*error);
      auto file = MovieTvSubtitle::fromText(std::get<std::string>(body), hit.codec, cancel);
      if (!file) return Search::Error::Failed;
      return SubtitleFile{file->path(), hit.name, hit.language, false, file, id};
    }
    return Search::Error::Failed;
  }

  MovieTvResult<std::string> picture(const MovieTvServer& server, const MovieTvOrigin& origin,
                                     const std::string& ref, int width, int height, Cancel cancel) const override {
    auto get = pictureWorker();
    if (!get) return Error{Reason::Unreachable};
    return get(server, origin, ref, width, height, cancel);
  }

  PictureWorker pictureWorker() const override {
    // Only the handle survives a fetch. Rebuild the authorized route and
    // headers each time. server_http still isolates advertised IP overrides.
    auto* handle = curl_easy_init();
    if (!handle) return {};
    std::shared_ptr<CURL> curl(handle, curl_easy_cleanup);
    return [curl](const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& ref,
                  int width, int height, Cancel cancel) -> MovieTvResult<std::string> {
      const auto source = plex::photoSource(ref);
      if (source.empty() || width <= 0 || height <= 0 || width > 4096 || height > 4096)
        return Error{Reason::InvalidAddress};
      Requests requests(server, origin, cancel);
      return requests.fetchOn(curl.get(), "/photo/:/transcode?width=" + std::to_string(width) +
                              "&height=" + std::to_string(height) + "&minSize=1&upscale=1&format=jpeg&url=" + source);
    };
  }
};

}  // namespace

std::optional<server_http::Candidate> plex::authorizedOrigin(
    const MovieTvServer& server, const MovieTvOrigin& origin,
    const std::string& platform, const std::string& accept) {
  if (server.credentials.userId.empty()) return {};
  const auto allowed = attempts(server);
  const auto* origins = std::get_if<Attempts>(&allowed);
  if (!origins || std::none_of(origins->begin(), origins->end(), [&](const auto& at) {
        return at.base == origin.base && at.route == origin.route && at.resolveIp == origin.resolveIp;
      }))
    return {};
  auto at = candidate(origin, server.credentials.deviceId, platform, accept);
  at.headers.push_back("X-Plex-Token: " + server.credentials.token);
  return at;
}

MovieTvResult<server_json::json> plex::request(const MovieTvServer& server, const MovieTvOrigin& origin,
                                              const std::string& path, MovieTvBrowse::Cancel cancel,
                                              const std::string& platform, const std::vector<std::string>& headers) {
  Requests requests(server, origin, cancel, platform, headers);
  return requests.read(path);
}

MovieTvResult<server_json::json> plex::metadata(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const std::string& key, Cancel cancel) {
  if (!validId(key)) return Error{Reason::InvalidAddress};
  Requests requests(server, origin, cancel);
  return requests.read("/library/metadata/" + key + "?includeGuids=1&includeOnDeck=1&includeMarkers=1&includeChapters=1",
                       Requests::Method::Title);
}

std::optional<MovieTvError> plex::selectTracks(const MovieTvServer& server, const MovieTvOrigin& origin,
                                               const std::string& part, const MovieTvTrack* audio,
                                               const MovieTvTrack* subtitle, Cancel cancel) {
  if (!validId(part) || (audio && !validId(audio->id)) || (subtitle && !validId(subtitle->id)))
    return Error{Reason::TrackUnavailable};
  if (cancel) return Error{Reason::Unreachable};
  // Once issued, wait for the bounded PUT to settle under the account gate.
  // Aborting its socket doesn't cancel a write already in the server's queue.
  const std::atomic<bool> finish{false};
  auto path = "/library/parts/" + part + "?allParts=0";
  if (audio) path += "&audioStreamID=" + audio->id;
  if (subtitle) path += "&subtitleStreamID=" + subtitle->id;
  return write(server, origin, path, Requests::Method::Put, finish);
}

MovieTvResult<std::string> plex::master(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const std::string& path, const std::vector<std::string>& headers,
                                        Cancel cancel) {
  Requests requests(server, origin, cancel, "Generic", headers, "*/*");
  return requests.fetch(path);
}

void plex::stop(const MovieTvServer& server, const MovieTvOrigin& origin, const std::string& session,
                bool uncertain, Cancel stopping) {
  if (!identifier(session)) return;
  Requests requests(server, origin, stopping, "Generic", {"X-Plex-Session-Identifier: " + session});
  // An interrupted start can still reach Plex after the first stop. Only
  // retry an ambiguous miss or transport failure, never a successful stop.
  for (auto delay : {0ms, 200ms, 800ms}) {
    const auto until = Clock::now() + delay;
    while (!stopping && Clock::now() < until) std::this_thread::sleep_for(20ms);
    if (stopping) return;
    auto result = requests.fetch("/video/:/transcode/universal/stop?session=" + session,
                                 Requests::Method::Get, 650);
    const auto* error = std::get_if<Error>(&result);
    if (!error || (error->reason != Reason::Unreachable && !(uncertain && error->reason == Reason::Expired)))
      return;
  }
}

const MovieTvClient& plexClient() {
  static const PlexClient client;
  return client;
}
