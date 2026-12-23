// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_client.h"

#include "file_util.h"
#include "server_json.h"
#include "strings.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <future>
#include <unordered_set>

using json = nlohmann::json;
using server_json::array;
using server_json::flag;
using server_json::member;
using server_json::number;
using server_json::text;
using server_json::unixTime;

namespace {

// Asked first: below 0.31.0 Stash lacks fields the sync asks for
// (career_start, career_end), and one unknown field fails a whole request.
constexpr const char* kQueryVersion = "{ version { version } }";
constexpr long kMinimumRelease = 31000;  // 0.31.0, as releaseNumber() has it

// Everything but the scenes, in one request. Scenes without a cover of
// their own still have a screenshot URL (Stash serves a placeholder there),
// so they are asked for separately.
constexpr const char* kQueryRest = R"({
  version { version }
  configuration { ui general { stashes { path excludeVideo } } }
  findPerformers(filter: {per_page: -1}) { performers {
    id name disambiguation alias_list gender birthdate country ethnicity hair_color eye_color
    height_cm measurements fake_tits tattoos piercings career_start career_end image_path favorite } }
  findStudios(filter: {per_page: -1}) { studios { id name image_path parent_studio { id } } }
  findTags(filter: {per_page: -1}) { tags { id name } }
  findGroups(filter: {per_page: -1}) { groups { id name date front_image_path studio { id } } }
  noCover: findScenes(scene_filter: {is_missing: "cover"}, filter: {per_page: -1}) { scenes { id } }
})";

constexpr const char* kQueryScenes = R"({
  findScenes(filter: {per_page: -1}) { scenes {
    id title code details director date created_at urls
    paths { screenshot }
    studio { id }
    performers { id }
    tags { id }
    groups { group { id } scene_index }
    files { path size mod_time width height duration frame_rate video_codec
            oshash: fingerprint(type: "oshash") } } }
})";

// Write-back (docs/stash.md, "Write-back safety"): the only three changes
// the client sends, fixed here. post() refuses any other document that has
// a mutation in it.
constexpr const char* kSetRating =
    "mutation SetRating($id: ID!, $rating100: Int) {"
    " sceneUpdate(input: {id: $id, rating100: $rating100}) { id } }";
constexpr const char* kAddPlays =
    "mutation AddPlays($id: ID!, $times: [Timestamp!]) {"
    " sceneAddPlay(id: $id, times: $times) { count } }";
// Adds and removes the given tags on a scene, keeping its others (never
// SET). Mutation fields run in order; one without tags is left out.
constexpr const char* kEditTags =
    "mutation EditTags($ids: [ID!], $add: [ID!], $remove: [ID!], $adding: Boolean!,"
    " $removing: Boolean!) {"
    " added: bulkSceneUpdate(input: {ids: $ids, tag_ids: {ids: $add, mode: ADD}})"
    " @include(if: $adding) { id }"
    " removed: bulkSceneUpdate(input: {ids: $ids, tag_ids: {ids: $remove, mode: REMOVE}})"
    " @include(if: $removing) { id } }";

// Deleting the playing file (docs/alpha/delete-file.md), only with Send to
// Stash on: a scene's files (its primary first) to pick the one playing by
// its path and oshash, and Stash's trash folder; then each change on one scene or
// one file: the scene with its files and generated files, or only its
// entries (as Clean does); another file made its primary; one file, or
// only its entry. Never a list of several.
constexpr const char* kQuerySceneFiles =
    "query SceneFiles($id: ID!) { findScene(id: $id) { id files { id path"
    " oshash: fingerprint(type: \"oshash\") } } configuration { general { deleteTrashPath } } }";
constexpr const char* kDeleteScene =
    "mutation DeleteScene($id: ID!) {"
    " sceneDestroy(input: {id: $id, delete_file: true, delete_generated: true}) }";
constexpr const char* kForgetScene =
    "mutation ForgetScene($id: ID!) { sceneDestroy(input: {id: $id, delete_file: false,"
    " delete_generated: true, destroy_file_entry: true}) }";
constexpr const char* kSetPrimaryFile =
    "mutation SetPrimaryFile($id: ID!, $file: ID!) {"
    " sceneUpdate(input: {id: $id, primary_file_id: $file}) { id } }";
constexpr const char* kDeleteFile = "mutation DeleteFile($id: ID!) { deleteFiles(ids: [$id]) }";
constexpr const char* kForgetFile = "mutation ForgetFile($id: ID!) { destroyFiles(ids: [$id]) }";

// Signing in (StashClient::signIn()): the key Stash has, read with the
// session the sign-in gave, and one made when it has none.
constexpr const char* kQueryKey = "{ configuration { general { apiKey username } } }";
constexpr const char* kMakeKey = "mutation { generateAPIKey(input: {clear: false}) }";

constexpr const char* kQueryActivity =
    "{ findScenes(filter: {per_page: -1}) { scenes { id rating100 play_history } } }";
constexpr const char* kQuerySceneActivity =
    "query Activity($id: ID!) { findScene(id: $id) { id rating100 play_history } }";

// A release's version ("v0.31.1") as major × 10⁶ + minor × 10³ + patch; -1
// for anything else, such as a development build ("v0.31.1-12-gabcdef0").
long releaseNumber(const std::string& version) {
  const char* v = version.c_str();
  if (*v == 'v') ++v;
  int major = 0, minor = 0, patch = 0, end = 0;
  if (std::sscanf(v, "%d.%d.%d%n", &major, &minor, &patch, &end) != 3 || v[end] != '\0') return -1;
  return major * 1000000L + minor * 1000L + patch;
}

std::string printed(const char* format, ...) {
  char buf[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  return buf;
}

bool mentions(const std::string& body, const char* word) {
  std::string lower = body.substr(0, 4096);
  for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return lower.find(word) != std::string::npos;
}

// Stash's 403 for an address outside its network while it has no login
// (its "external access" check, and its tripwire after one).
bool publicRefusal(long status, const std::string& body) {
  return status == 403 && mentions(body, "internet");
}

// Signing in: connecting may take this long.
constexpr long kConnectSeconds = 10;

// An id, which GraphQL sends as a string; 0 if there is none.
int64_t id(const json& object) {
  const auto it = object.find("id");
  if (it == object.end() || !it->is_string()) return 0;
  return std::strtoll(it->get_ref<const std::string&>().c_str(), nullptr, 10);
}

// The id of a linked object ({"studio": {"id": "3"}}), 0 if none.
int64_t linkedId(const json& object, const char* key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_object() ? id(*it) : 0;
}

// An image URL; empty for Stash's placeholder ("&default=true").
std::string image(const json& object, const char* key) {
  std::string url = text(object, key);
  return url.find("default=true") != std::string::npos ? std::string() : url;
}

// Stash's way of saying "no date" for groups.
std::string date(const json& object, const char* key) {
  std::string d = text(object, key);
  return d == "0001-01-01" ? std::string() : d;
}

void readScenes(const json& scenes, const std::unordered_set<int64_t>& noCover, StashData& data) {
  data.scenes.reserve(scenes.size());
  for (const json& j : scenes) {
    StashData::Scene s;
    s.id = id(j);
    s.title = text(j, "title");
    s.code = text(j, "code");
    s.details = text(j, "details");
    s.director = text(j, "director");
    s.date = text(j, "date");
    s.createdAt = unixTime(text(j, "created_at"));
    s.studio = linkedId(j, "studio");
    for (const json& p : array(j, "performers")) s.performers.push_back(id(p));
    for (const json& t : array(j, "tags")) s.tags.push_back(id(t));
    for (const json& g : array(j, "groups")) s.groups.emplace_back(linkedId(g, "group"), number<int>(g, "scene_index"));
    for (const json& u : array(j, "urls"))
      if (u.is_string()) s.urls.push_back(u.get<std::string>());
    if (const auto paths = j.find("paths"); paths != j.end() && paths->is_object() && !noCover.count(s.id))
      s.cover = image(*paths, "screenshot");
    for (const json& f : array(j, "files")) {
      if (f.contains("path") && f["path"].is_null()) {
        if (s.files.empty()) s.primarySkipped = true;
        continue;
      }
      StashData::File file;
      file.path = text(f, "path");
      file.size = number<uint64_t>(f, "size");
      file.modified = unixTime(text(f, "mod_time"));
      file.width = number<int>(f, "width");
      file.height = number<int>(f, "height");
      file.duration = number<double>(f, "duration");
      file.fps = number<double>(f, "frame_rate");
      file.codec = text(f, "video_codec");
      file.oshash = text(f, "oshash");
      s.files.push_back(std::move(file));
    }
    data.scenes.push_back(std::move(s));
  }
}

void readRest(const json& d, StashData& data) {
  if (const auto v = d.find("version"); v != d.end() && v->is_object()) data.version = text(*v, "version");
  data.vrTag = "Virtual Reality";  // Stash's default
  if (const auto c = d.find("configuration"); c != d.end() && c->is_object())
    if (const auto ui = c->find("ui"); ui != c->end() && ui->is_object())
      if (const std::string tag = text(*ui, "vrTag"); !tag.empty()) data.vrTag = tag;
  for (const json& f : array(member(member(d, "configuration"), "general"), "stashes")) {
    const bool videos = !flag(f, "excludeVideo");
    if (const std::string path = text(f, "path"); videos && !path.empty())
      data.libraryFolders.push_back(path);
  }

  for (const json& j : array(member(d, "findPerformers"), "performers")) {
    StashData::Performer p;
    p.id = id(j);
    p.name = text(j, "name");
    p.disambiguation = text(j, "disambiguation");
    for (const json& a : array(j, "alias_list"))
      if (a.is_string()) p.aliases.push_back(a.get<std::string>());
    p.gender = text(j, "gender");
    p.birthdate = text(j, "birthdate");
    p.country = text(j, "country");
    p.ethnicity = text(j, "ethnicity");
    p.hairColor = text(j, "hair_color");
    p.eyeColor = text(j, "eye_color");
    p.heightCm = number<int>(j, "height_cm");
    p.measurements = text(j, "measurements");
    p.fakeTits = text(j, "fake_tits");
    p.tattoos = text(j, "tattoos");
    p.piercings = text(j, "piercings");
    p.careerStart = text(j, "career_start");
    p.careerEnd = text(j, "career_end");
    p.image = image(j, "image_path");
    p.favorite = flag(j, "favorite");
    data.performers.push_back(std::move(p));
  }
  for (const json& j : array(member(d, "findStudios"), "studios"))
    data.studios.push_back({id(j), text(j, "name"), image(j, "image_path"), linkedId(j, "parent_studio")});
  for (const json& j : array(member(d, "findTags"), "tags"))
    data.tags.push_back({id(j), text(j, "name")});
  for (const json& j : array(member(d, "findGroups"), "groups"))
    data.groups.push_back(
        {id(j), text(j, "name"), date(j, "date"), image(j, "front_image_path"), linkedId(j, "studio")});
}

// Stash can return raw filename bytes in JSON. On a failed parse, discard only
// invalid UTF-8 in path strings, then let the same parser check the response.
std::string withoutInvalidPaths(const std::string& body) {
  std::string clean;
  size_t copied = 0;
  size_t pathValue = std::string::npos;
  for (size_t start = body.find('"'); start != std::string::npos;) {
    size_t end = body.find_first_of("\"\\", start + 1);
    while (end != std::string::npos && body[end] == '\\')
      end = body.find_first_of("\"\\", end + 2);
    if (end == std::string::npos) break;
    const size_t length = end - start + 1;
    if (start == pathValue) {
      std::string token = body.substr(start, length);
      if (!validUtf8(token)) {
        // Check the original string syntax with its non-ASCII bytes masked.
        // '?' cannot complete an escape. The masked string is never used as a path.
        for (char& c : token)
          if (static_cast<unsigned char>(c) >= 0x80) c = '?';
        if (json::parse(token, nullptr, false).is_string()) {
          clean.append(body, copied, start - copied);
          clean += "null";
          copied = end + 1;
        }
      }
    }
    if (length == 6 && body.compare(start, length, "\"path\"") == 0) {
      const size_t colon = body.find_first_not_of(" \t\r\n", end + 1);
      if (colon != std::string::npos && body[colon] == ':')
        pathValue = body.find_first_not_of(" \t\r\n", colon + 1);
    }
    start = body.find('"', end + 1);
  }
  if (copied != 0) clean.append(body, copied, std::string::npos);
  return clean;
}

// The response's data, or false with the server's first error.
bool parseResponse(const std::string& body, json& data, std::string& error,
                   const StashSetupStrings& t, bool skipInvalidPaths = false) {
  json root = json::parse(body, nullptr, false);
  if (root.is_discarded() && skipInvalidPaths)
    root = json::parse(withoutInvalidPaths(body), nullptr, false);
  if (root.is_discarded() || !root.is_object()) {
    error = t.notStash;
    return false;
  }
  const json& errors = array(root, "errors");
  if (!errors.empty()) {
    const std::string message = errors[0].is_object() ? text(errors[0], "message") : std::string();
    error = printed(t.stashSaid, message.empty() ? "error" : message.c_str());
    return false;
  }
  const auto d = root.find("data");
  if (d == root.end() || !d->is_object()) {
    error = t.notStash;
    return false;
  }
  data = std::move(*d);
  return true;
}

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

MediaClient::Activity activityOf(const json& scene) {
  MediaClient::Activity a;
  a.rating100 = number<int>(scene, "rating100", -1);
  for (const json& t : array(scene, "play_history"))
    if (t.is_string())
      if (const int64_t when = unixTime(t.get<std::string>())) a.plays.push_back(when);
  return a;
}

// "2026-10-24T18:03:12Z".
std::string rfc3339(int64_t seconds) {
  const time_t t = static_cast<time_t>(seconds);
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

}  // namespace

const MediaServer& stashServer();

StashClient::StashClient(const std::string& url, std::string apiKey, bool unverified)
    : MediaClient(stashServer(), url, std::move(apiKey), unverified) {}

bool StashClient::post(const std::string& query, std::string& body, std::string& error,
                       StashProblem& problem, const json& variables, bool slow) {
  reached_ = false;
  problem = StashProblem::Other;
  const bool deleting = query == kDeleteScene || query == kForgetScene ||
                        query == kSetPrimaryFile || query == kDeleteFile || query == kForgetFile;
  if (query.find("mutation") != std::string::npos && query != kSetRating && query != kAddPlays &&
      query != kEditTags && !(deleting && writeBack_)) {
    error = "Stash: refused to send a change other than a rating, a play, tags or a deletion "
            "with Send to Stash on";
    return false;
  }
  json payload{{"query", query}};
  if (!variables.is_null()) payload["variables"] = variables;
  // Deleting's go only where Stash answered, never on to the fallback port
  // after a failed try.
  Call call{"/graphql", payload.dump(), true, slow, deleting};
  long status = 0;
  if (!send(call, status, body, error, problem)) return false;
  const StashSetupStrings& t = said();
  // GraphQL errors come with 200, or with 422 and a body that says why.
  if (publicRefusal(status, body)) {
    error = t.publicRefused;
    return false;
  }
  if (status == 401) {
    problem = apiKey_.empty() ? StashProblem::NeedsSignIn : StashProblem::KeyRefused;
    error = apiKey_.empty() ? t.needsSignIn : t.keyRefused;
    return false;
  }
  if (status != 200 && status != 422) {
    error = httpProblem(status, body);
    return false;
  }
  problem = StashProblem::None;
  return true;
}

bool StashClient::fetch(StashData& data, Timings& timings) {
  const auto start = std::chrono::steady_clock::now();
  error_.clear();
  problem_ = StashProblem::None;
  received_ = 0;
  // The version first: an older Stash gets nothing else asked.
  std::string versionBody;
  json versionData;
  if (!post(kQueryVersion, versionBody, error_, problem_, json()) ||
      !parseResponse(versionBody, versionData, error_, said())) {
    if (problem_ == StashProblem::None) problem_ = StashProblem::Other;
    return false;
  }
  const long release = releaseNumber(text(member(versionData, "version"), "version"));
  if (release >= 0 && release < kMinimumRelease) {
    error_ = said().tooOld;
    problem_ = StashProblem::TooOld;
    return false;
  }

  // The scenes take most of the time; the rest comes meanwhile.
  std::string restBody, restError;
  StashProblem restProblem = StashProblem::None;
  auto rest = std::async(std::launch::async, [&] {
    return post(kQueryRest, restBody, restError, restProblem, json(), true);
  });
  std::string scenesBody, scenesError;
  StashProblem scenesProblem = StashProblem::None;
  const bool scenesOk = post(kQueryScenes, scenesBody, scenesError, scenesProblem, json(), true);
  const bool restOk = rest.get();
  timings.fetchMs = msSince(start);
  timings.bytes = restBody.size() + scenesBody.size();
  if (!scenesOk || !restOk) {
    error_ = scenesOk ? restError : scenesError;
    problem_ = scenesOk ? restProblem : scenesProblem;
    return false;
  }

  const auto parseStart = std::chrono::steady_clock::now();
  json restData, scenesData;
  if (!parseResponse(restBody, restData, error_, said(), true) ||
      !parseResponse(scenesBody, scenesData, error_, said(), true)) {
    problem_ = StashProblem::Other;
    // A development build without the fields a release from 0.31.0 has.
    if (release < 0 && error_.find("Cannot query field") != std::string::npos) {
      error_ = said().tooOld;
      problem_ = StashProblem::TooOld;
    }
    return false;
  }
  data = StashData{};
  data.server = server();
  data.syncedAt = static_cast<int64_t>(std::time(nullptr));
  readRest(restData, data);
  std::unordered_set<int64_t> noCover;
  for (const json& s : array(member(restData, "noCover"), "scenes")) noCover.insert(id(s));
  readScenes(array(member(scenesData, "findScenes"), "scenes"), noCover, data);
  timings.parseMs = msSince(parseStart);
  return true;
}

MediaClient::Answer StashClient::identify() {
  const StashSetupStrings& t = said();
  std::string body;
  json data;
  if (post(kQueryVersion, body, error_, problem_, json())) {
    if (parseResponse(body, data, error_, said())) {
      const long release = releaseNumber(text(member(data, "version"), "version"));
      if (release < 0 || release >= kMinimumRelease) return Answer::Open;
      error_ = t.tooOld;
      return Answer::Failed;
    }
    if (error_ != t.notStash) return Answer::Failed;  // Stash's own error
  } else if (problem_ == StashProblem::NeedsSignIn) {
    return Answer::NeedsSignIn;
  } else if (error_ == t.publicRefused) {
    return Answer::Failed;
  }
  return Answer::Unreached;
}

bool StashClient::request(const char* query, const json& variables, json& data, bool slow) {
  error_.clear();
  std::string body;
  if (!post(query, body, error_, problem_, variables, slow)) return false;
  if (!parseResponse(body, data, error_, said())) {
    problem_ = StashProblem::Other;
    return false;
  }
  return true;
}

bool StashClient::fetchActivity(std::unordered_map<int64_t, Activity>& activity) {
  json d;
  if (!request(kQueryActivity, json(), d, true)) return false;
  activity.clear();
  for (const json& s : array(member(d, "findScenes"), "scenes"))
    if (const int64_t scene = id(s)) activity[scene] = activityOf(s);
  return true;
}

bool StashClient::fetchActivity(int64_t scene, Activity& activity, bool& exists) {
  json d;
  if (!request(kQuerySceneActivity, json{{"id", std::to_string(scene)}}, d)) return false;
  const json& s = member(d, "findScene");
  exists = id(s) == scene;
  activity = exists ? activityOf(s) : Activity{};
  return true;
}

bool StashClient::sceneFiles(int64_t scene, std::vector<SceneFile>& files, std::string& trash,
                             bool& exists) {
  json d;
  if (!request(kQuerySceneFiles, json{{"id", std::to_string(scene)}}, d)) return false;
  const json& s = member(d, "findScene");
  exists = id(s) == scene;
  files.clear();
  for (const json& f : array(s, "files")) files.push_back({id(f), text(f, "path"), text(f, "oshash")});
  trash = text(member(member(d, "configuration"), "general"), "deleteTrashPath");
  return true;
}

namespace {

// A deletion's change answered with true (or the scene's id).
bool took(const json& d, const char* key, int64_t scene = 0) {
  const auto it = d.find(key);
  return it != d.end() && (scene ? id(*it) == scene : it->is_boolean() && it->get<bool>());
}

}  // namespace

bool StashClient::destroyScene(int64_t scene, bool fromDisk) {
  json d;
  if (!request(fromDisk ? kDeleteScene : kForgetScene, json{{"id", std::to_string(scene)}}, d))
    return false;
  if (took(d, "sceneDestroy")) return true;
  error_ = "Stash did not delete the scene";
  return false;
}

bool StashClient::setPrimaryFile(int64_t scene, int64_t file) {
  json d;
  const json variables{{"id", std::to_string(scene)}, {"file", std::to_string(file)}};
  if (!request(kSetPrimaryFile, variables, d)) return false;
  if (took(d, "sceneUpdate", scene)) return true;
  error_ = "Stash did not change the scene's file";
  return false;
}

bool StashClient::destroyFile(int64_t file, bool fromDisk) {
  json d;
  if (!request(fromDisk ? kDeleteFile : kForgetFile, json{{"id", std::to_string(file)}}, d))
    return false;
  if (took(d, fromDisk ? "deleteFiles" : "destroyFiles")) return true;
  error_ = "Stash did not delete the file";
  return false;
}

bool StashClient::signIn(const std::string& user, const std::string& password, std::string& apiKey,
                         bool& refused) {
  error_.clear();
  apiKey.clear();
  refused = false;
  problem_ = StashProblem::Other;
  CURL* curl = curl_easy_init();
  if (!curl) {
    error_ = "Stash: no HTTP client";
    return false;
  }
  const StashSetupStrings& t = said();
  std::string body;
  char message[CURL_ERROR_SIZE] = "";
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");  // the session cookie, for the requests after
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stashAppend<>);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, kConnectSeconds);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, message);
  // One POST on this handle: its HTTP status, 0 if Stash wasn't reached. The
  // login form follows a redirect only to the same path (http → https): an
  // older Stash answers a sign-in with one to its home page.
  auto send = [&](const char* path, const std::string& fields, curl_slist* headers) {
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, fields.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(fields.size()));
    const StashReply reply = stashPerform(
        curl, address_, path,
        [&] {
          body.clear();
          message[0] = '\0';
        },
        std::string(path) != "/login");
    reached_ = reply.code == CURLE_OK;
    if (reply.code != CURLE_OK) {
      error_ = stashUnreachable(reply.code, t);
      if (stashUntrusted(reply.code)) problem_ = StashProblem::Certificate;
      std::fprintf(stderr, "Stash: %s\n", *message ? message : curl_easy_strerror(reply.code));
      return 0L;
    }
    if (reply.elsewhere) {
      error_ = t.elsewhere;
      return 0L;
    }
    return reply.status;
  };
  auto escaped = [&](const std::string& s) {
    char* e = curl_easy_escape(curl, s.c_str(), static_cast<int>(s.size()));
    const std::string out = e ? e : "";
    curl_free(e);
    return out;
  };
  curl_slist* headers = curl_slist_append(nullptr, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Accept: application/json");
  auto query = [&](const char* document, json& data) {
    const long status = send("/graphql", json{{"query", document}}.dump(), headers);
    if (!status) return false;
    if (publicRefusal(status, body)) {
      error_ = t.publicRefused;
      return false;
    }
    if (status == 401 || status == 403) {
      refused = true;
      error_ = t.wrongLogin;
      return false;
    }
    if (status != 200 && status != 422) {
      error_ = httpProblem(status, body);
      return false;
    }
    return parseResponse(body, data, error_, said());
  };

  // Stash's login form answers 200 (older ones a redirect) and sets the
  // session cookie, or 401. A Stash without a login takes the query
  // without it, so the query decides.
  bool ok = false;
  json data;
  if (send("/login", "username=" + escaped(user) + "&password=" + escaped(password), nullptr) &&
      query(kQueryKey, data)) {
    const json& general = member(member(data, "configuration"), "general");
    apiKey = text(general, "apiKey");
    ok = true;
    // A login but no key yet: one is made. A key there is never replaced,
    // as other apps may use it.
    if (apiKey.empty() && !text(general, "username").empty()) {
      ok = query(kMakeKey, data);
      if (ok) apiKey = text(data, "generateAPIKey");
      if (ok && apiKey.empty()) {
        error_ = "Stash made no API key";
        ok = false;
      }
    }
  }
  if (ok) problem_ = StashProblem::None;
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return ok;
}

bool StashClient::setRating(int64_t scene, int rating100) {
  json variables{{"id", std::to_string(scene)}, {"rating100", nullptr}};
  if (rating100 > 0) variables["rating100"] = rating100;
  json d;
  if (!request(kSetRating, variables, d)) return false;
  if (id(member(d, "sceneUpdate")) != scene) {
    error_ = "Stash did not take the rating";
    return false;
  }
  return true;
}

bool StashClient::addPlays(int64_t scene, const std::vector<int64_t>& times) {
  if (times.empty()) return true;  // Stash would count one play now
  json list = json::array();
  for (const int64_t t : times) list.push_back(rfc3339(t));
  json d;
  if (!request(kAddPlays, json{{"id", std::to_string(scene)}, {"times", list}}, d)) return false;
  if (!member(d, "sceneAddPlay").contains("count")) {
    error_ = "Stash did not take the plays";
    return false;
  }
  return true;
}

bool StashClient::editTags(int64_t scene, const std::vector<int64_t>& add,
                           const std::vector<int64_t>& remove) {
  if (add.empty() && remove.empty()) return true;
  auto ids = [](const std::vector<int64_t>& list) {
    json a = json::array();
    for (const int64_t id : list) a.push_back(std::to_string(id));
    return a;
  };
  const json variables{{"ids", ids({scene})}, {"add", ids(add)}, {"remove", ids(remove)},
                       {"adding", !add.empty()}, {"removing", !remove.empty()}};
  json d;
  if (!request(kEditTags, variables, d)) return false;
  // Each part sent answers with the scene.
  auto took = [&](const char* key) {
    for (const json& s : array(d, key))
      if (id(s) == scene) return true;
    return false;
  };
  if ((!add.empty() && !took("added")) || (!remove.empty() && !took("removed"))) {
    error_ = "Stash did not take the tags";
    return false;
  }
  return true;
}
