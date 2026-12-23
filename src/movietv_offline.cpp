// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_offline.h"

#include "file_util.h"
#include "location.h"
#include "movietv_store.h"
#include "movietv_subtitles.h"
#include "offline.h"
#include "server_json.h"
#include "stash_images.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

MovieTvPlay MovieTvCopy::play() const { return {server, item.id, version.id}; }

VideoKey MovieTvPlay::key(const std::string& service) const { return {service + "." + server, item + "." + version}; }

VideoKey MovieTvCopy::key() const { return play().key(service); }

std::string MovieTvCopy::locator() const {
  if (version.parts.size() != 1) return {};
  return movieTvLocator(server, item.id, version.id, version.parts.front().name);
}

std::string MovieTvCopy::source() const {
  const auto path = locator();
  return path.empty() ? std::string() : "movietv:" + path.substr(path.find("://") + 3);
}

std::string MovieTvCopy::captionPath(const std::string& root, const std::string& track) const {
  const auto it = captions.find(track);
  if (it == captions.end()) return {};
  return (fs::path(root) / Offline::kFolder / ".movietv" / assets / it->second).string();
}

std::string MovieTvCopy::posterPath(const std::string& root) const {
  if (poster.empty()) return {};
  return (fs::path(root) / Offline::kFolder / ".movietv" / assets / poster).string();
}

MovieTvBookmark movieTvBookmark(const MovieTvItem& item) {
  return {std::llround(item.position * 1000), item.watched, item.playCount, item.progressChangedMs};
}

namespace movie_download {
namespace {

using namespace server_json;
using Kind = TitleSegment::Kind;
using Type = MovieTvItem::Type;

bool label(const std::string& s) {
  return s.size() <= 1024 && s.find('\0') == s.npos && validUtf8(s);
}

bool id(const std::string& s) { return !s.empty() && label(s); }

bool seconds(double d) { return d >= 0 && d <= 365 * 86400; }

bool valid(const MovieTvCopy& copy) {
  const auto& item = copy.item;
  const auto& v = copy.version;
  if (copy.server.size() != 32 || copy.server.find_first_not_of("0123456789abcdef") != std::string::npos ||
      !id(copy.service) || !movieTvClient(copy.service) || !id(item.id) || !id(v.id) || v.parts.size() != 1 ||
      (item.type != Type::Movie && item.type != Type::Video && item.type != Type::Episode) ||
      !label(item.title) || !label(item.showTitle) || !label(item.showId) || !label(item.seasonId) ||
      !id(item.section) || !seconds(item.duration) || !seconds(item.position) || !seconds(v.duration) ||
      !label(v.container) || !label(v.video) || !label(v.audio) || !label(v.frameRate)) return false;
  const auto& p = v.parts.front();
  if (!id(p.id) || !p.bytes || p.bytes > INT64_MAX || !seconds(p.duration) || p.tracks.size() > 256 ||
      p.name == "." || p.name == ".." || p.name == ".movietv" || copy.locator().empty()) return false;
  std::set<std::string> external;
  for (const auto& t : p.tracks) {
    if (!label(t.id) || !label(t.name) || !label(t.title) || !label(t.codec) || !label(t.language) || !label(t.profile) ||
        !label(t.transfer) || !(t.fps >= 0 && t.fps <= 10000) || (t.index && *t.index < 0)) return false;
    if (t.external && t.type == MovieTvTrack::Type::Subtitle &&
        (t.id.empty() || !external.insert(t.id).second)) return false;
  }
  return true;
}

// Parse only nonnegative integers within the destination's range. In
// particular, a malformed saved edit must never turn into a restart at 0.
int64_t integer(const json& row, const char* key, int64_t fallback = -1) {
  const auto it = row.find(key);
  if (it == row.end() || !it->is_number_integer()) return fallback;
  const auto value = it->get<int64_t>();
  return value < 0 ? fallback : value;
}

int count(const json& row, const char* key) {
  const auto n = integer(row, key, 0);
  return n <= INT32_MAX ? static_cast<int>(n) : 0;
}

bool readBookmark(const json& row, MovieTvBookmark& b) {
  b.positionMs = integer(row, "position");
  if (!seconds(b.positionMs / 1000.) || !row.contains("watched") || !row["watched"].is_boolean()) return false;
  b.watched = flag(row, "watched");
  if (row.contains("count")) {
    const auto n = integer(row, "count");
    if (n < 0) return false;
    b.playCount = n;
  }
  return true;
}

MovieTvSiblings readSiblings(const json& row) {
  if (!row.contains("siblings")) return {};
  // A rejected snapshot must still guard completion after another restart,
  // even if the server has since ungrouped the title.
  auto result = std::make_shared<std::map<std::string, MovieTvBookmark>>();
  const auto& entries = array(row, "siblings");
  if (entries.size() > MovieTvProgress::kMaxSiblings) return result;
  const auto selected = text(row, "item");
  for (const auto& entry : entries) {
    const auto item = text(entry, "item");
    MovieTvBookmark b;
    if (entry.size() != 4 || !id(item) || item == selected || !readBookmark(entry, b) ||
        !b.playCount || !result->emplace(item, b).second) {
      result->clear();
      break;
    }
  }
  return result;
}

json track(const MovieTvTrack& t) {
  json j{{"type", int(t.type)}, {"id", t.id}, {"name", t.name}, {"codec", t.codec},
         {"language", t.language}, {"selected", t.selected}, {"external", t.external},
         {"profile", t.profile}, {"transfer", t.transfer}, {"depth", t.bitDepth},
         {"channels", t.channels}, {"dv", t.dolbyVisionProfile}, {"fps", t.fps}};
  if (t.index) j["index"] = *t.index;
  if (!t.title.empty()) j["title"] = t.title;
  if (t.forced) j["forced"] = true;
  if (t.hearingImpaired) j["hearingImpaired"] = *t.hearingImpaired;
  if (t.visualImpaired) j["visualImpaired"] = *t.visualImpaired;
  return j;
}

bool readTracks(const json& rows, MovieTvCopy& copy, bool done) {
  if (rows.size() > 256) return false;
  std::set<std::string> names;
  for (const auto& j : rows) {
    const auto type = integer(j, "type");
    if (type < 0 || type > int(MovieTvTrack::Type::Subtitle) ||
        !j.contains("external") || !j["external"].is_boolean() ||
        !j.contains("selected") || !j["selected"].is_boolean()) return false;
    MovieTvTrack t;
    t.type = static_cast<MovieTvTrack::Type>(type);
    t.id = text(j, "id");
    t.name = text(j, "name");
    t.title = text(j, "title");
    t.forced = flag(j, "forced");
    if (j.contains("hearingImpaired")) t.hearingImpaired = flag(j, "hearingImpaired");
    if (j.contains("visualImpaired")) t.visualImpaired = flag(j, "visualImpaired");
    t.codec = text(j, "codec");
    t.language = text(j, "language");
    t.selected = flag(j, "selected");
    t.external = flag(j, "external");
    if (j.contains("index")) {
      const auto index = integer(j, "index");
      if (index < 0 || index > INT32_MAX) return false;
      t.index = static_cast<int>(index);
    }
    t.profile = text(j, "profile");
    t.transfer = text(j, "transfer");
    t.bitDepth = count(j, "depth");
    t.channels = count(j, "channels");
    t.dolbyVisionProfile = count(j, "dv");
    t.fps = number<double>(j, "fps");
    if (done && t.external) {
      const auto name = text(j, "caption");
      if (t.type != MovieTvTrack::Type::Subtitle || name.size() > 16 || name.empty() || name.front() == '.' ||
          !label(name) || name.find('/') != name.npos ||
          name.find_first_not_of("0123456789") != name.find('.') || !isSubtitleFile(name) ||
          name.find('.') != name.rfind('.') || !names.insert(name).second) return false;
      copy.captions.emplace(t.id, name);
    }
    copy.version.parts.front().tracks.push_back(std::move(t));
  }
  return true;
}

}  // namespace

std::shared_ptr<MovieTvCopy> describe(const MovieTvPlay& play, const std::string& service,
                                      const MovieTvTitle& title) {
  if (play.item != title.item.id || play.version.empty() ||
      title.playItems.size() > MovieTvProgress::kMaxSiblings + 1) return {};
  const auto* version = title.version(play.version);
  if (!version || version->parts.size() != 1 || version->parts.front().downloadRef.empty() ||
      std::count_if(title.versions.begin(), title.versions.end(),
                    [&](const auto& v) { return v.id == play.version; }) != 1) return {};
  const auto* item = title.playItem(*version);
  if (!item || !item->playbackAllowed) return {};
  auto result = std::make_shared<MovieTvCopy>();
  result->service = service;
  result->server = play.server;
  result->item = *item;
  result->item.poster.clear();
  result->item.landscape.clear();
  result->item.playlist.reset();
  result->version = *version;
  result->version.canDelete = false;
  auto& p = result->version.parts.front();
  p.previewIndex.clear();
  p.downloadRef.clear();
  for (auto& t : p.tracks) t.reference.clear();
  if (!valid(*result)) return {};
  for (const auto& c : title.timeline.chapters)
    if (result->timeline.chapters.size() < 256 && seconds(c.time) && label(c.title))
      result->timeline.chapters.push_back(c);
  for (const auto& m : title.timeline.segments)
    if (result->timeline.segments.size() < 64 && seconds(m.begin) && seconds(m.end) && m.end > m.begin)
      result->timeline.segments.push_back(m);
  return result;
}

json save(const MovieTvCopy& copy) {
  const auto& i = copy.item;
  const auto& v = copy.version;
  const auto& p = v.parts.front();
  json j{{"server", copy.server}, {"service", copy.service}, {"item", i.id}, {"type", int(i.type)},
         {"title", i.title}, {"section", i.section}, {"show", i.showId}, {"showTitle", i.showTitle},
         {"seasonId", i.seasonId}, {"year", i.year}, {"season", i.season}, {"episode", i.episode},
         {"duration", i.duration}, {"version", v.id}, {"container", v.container}, {"video", v.video},
         {"audio", v.audio}, {"frameRate", v.frameRate}, {"width", v.width}, {"height", v.height},
         {"channels", v.channels}, {"kbps", v.kbps}, {"versionDuration", v.duration}, {"mvc", v.mvc},
         {"part", p.id}, {"name", p.name}, {"bytes", p.bytes}, {"partDuration", p.duration},
         {"assets", copy.assets}, {"poster", copy.poster}, {"tracks", json::array()}};
  for (const auto& t : p.tracks) {
    auto row = track(t);
    if (auto it = copy.captions.find(t.id); t.external && it != copy.captions.end()) row["caption"] = it->second;
    j["tracks"].push_back(std::move(row));
  }
  for (const auto& c : copy.timeline.chapters)
    j["chapters"].push_back({{"time", c.time}, {"title", c.title}});
  for (const auto& m : copy.timeline.segments)
    j["segments"].push_back({{"kind", int(m.kind)}, {"begin", m.begin}, {"end", m.end}});
  return j;
}

std::shared_ptr<const MovieTvCopy> load(const json& j, bool done) {
  auto copy = std::make_shared<MovieTvCopy>();
  copy->server = text(j, "server");
  copy->service = text(j, "service");
  copy->assets = text(j, "assets");
  copy->poster = text(j, "poster");
  if ((!copy->assets.empty() && (copy->assets.size() != 32 ||
       copy->assets.find_first_not_of("0123456789abcdef") != std::string::npos)) ||
      (!copy->poster.empty() && copy->poster != "poster.jpg")) return {};
  auto& i = copy->item;
  const auto type = integer(j, "type");
  if (type < 0 || type > int(Type::Video)) return {};
  i.type = static_cast<Type>(type);
  i.id = text(j, "item");
  i.title = text(j, "title");
  i.section = text(j, "section");
  i.showId = text(j, "show");
  i.showTitle = text(j, "showTitle");
  i.seasonId = text(j, "seasonId");
  i.year = count(j, "year");
  i.season = count(j, "season");
  i.episode = count(j, "episode");
  i.duration = number<double>(j, "duration");
  auto& v = copy->version;
  v.id = text(j, "version");
  v.container = text(j, "container");
  v.video = text(j, "video");
  v.audio = text(j, "audio");
  v.frameRate = text(j, "frameRate");
  v.width = count(j, "width");
  v.height = count(j, "height");
  v.channels = count(j, "channels");
  v.kbps = count(j, "kbps");
  v.duration = number<double>(j, "versionDuration");
  v.mvc = flag(j, "mvc");
  v.parts.push_back({text(j, "part"), text(j, "name"), static_cast<uint64_t>(integer(j, "bytes", 0)),
                     number<double>(j, "partDuration")});
  if (!j.contains("tracks") || !j["tracks"].is_array() ||
      !readTracks(j["tracks"], *copy, done) || !valid(*copy)) return {};
  if (copy->assets.empty() != (copy->captions.empty() && copy->poster.empty()) ||
      (!done && !copy->assets.empty())) return {};
  for (const auto& c : array(j, "chapters")) {
    if (copy->timeline.chapters.size() >= 256) break;
    const auto time = number<double>(c, "time", -1);
    const auto title = text(c, "title");
    if (seconds(time) && label(title)) copy->timeline.chapters.push_back({time, title});
  }
  for (const auto& m : array(j, "segments")) {
    if (copy->timeline.segments.size() >= 64) break;
    const auto kind = integer(m, "kind");
    const auto begin = number<double>(m, "begin", -1), end = number<double>(m, "end", -1);
    if ((kind == int(Kind::Intro) || kind == int(Kind::Credits)) && seconds(begin) && seconds(end) && end > begin)
      copy->timeline.segments.push_back({static_cast<Kind>(kind), begin, end});
  }
  return copy;
}

json save(const MovieTvProgress& progress) {
  const auto& b = progress.baseline;
  json row{{"position", b.positionMs}, {"watched", b.watched}};
  if (b.playCount) row["count"] = *b.playCount;
  if (b.changedMs) row["changed"] = *b.changedMs;
  if (progress.siblings) {
    auto entries = json::array();
    for (const auto& [item, mark] : *progress.siblings) {
      if (!mark.playCount || entries.size() == MovieTvProgress::kMaxSiblings) {
        entries.clear();
        break;
      }
      entries.push_back({{"item", item}, {"position", mark.positionMs}, {"watched", mark.watched},
                         {"count", *mark.playCount}});
    }
    row["siblings"] = std::move(entries);
  }
  if (const auto& edit = progress.pending) {
    row["pending"] = {{"position", edit->positionMs}, {"duration", edit->durationMs},
                      {"finished", edit->finished}, {"changed", edit->changedMs}};
    if (!edit->version.empty()) row["pending"]["version"] = edit->version;
  }
  return row;
}

std::optional<MovieTvProgress> progress(const json& row) {
  MovieTvProgress result;
  auto& b = result.baseline;
  if (!readBookmark(row, b)) return {};
  if (row.contains("changed")) {
    b.changedMs = integer(row, "changed");
    if (*b.changedMs < 0) return {};
  }
  if (row.contains("pending")) {
    const auto& j = row["pending"];
    MovieTvEdit edit{integer(j, "position"), integer(j, "duration"), integer(j, "changed"), flag(j, "finished")};
    if (j.contains("version")) {
      edit.version = text(j, "version");
      if (!id(edit.version)) return {};
    }
    if (edit.positionMs < 0 || edit.durationMs <= 0 || !seconds(edit.durationMs / 1000.) ||
        edit.positionMs > edit.durationMs || (edit.finished && edit.positionMs != edit.durationMs) ||
        edit.changedMs < 0 ||
        !j.contains("finished") || !j["finished"].is_boolean()) return {};
    result.pending = edit;
  }
  result.siblings = readSiblings(row);
  return result;
}

namespace {

bool directory(const fs::path& path) {
  struct stat st;
  return ::lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// Only generated names in a fresh directory. Never overwrite or adopt an
// existing directory on a removable drive.
bool newDirectory(MovieTvCopy& copy, const std::string& root) {
  if (!copy.assets.empty()) return true;
  const auto folder = fs::path(root) / Offline::kFolder;
  const auto base = folder / ".movietv";
  if (!directory(folder) || (::mkdir(base.c_str(), 0700) && !directory(base))) return false;
  auto name = MovieTvStore::newId();
  if (::mkdir((base / name).c_str(), 0700)) return false;
  copy.assets = std::move(name);
  return true;
}

std::string extension(const std::string& codec) {
  const auto c = lowerCase(codec);
  if (c == "srt" || c == "subrip") return ".srt";
  if (c == "vtt" || c == "webvtt") return ".vtt";
  if (c == "ass" || c == "ssa") return ".ass";
  return ".sup";  // MovieTvSubtitle already checked the format
}

}  // namespace

void removeAssets(const MovieTvCopy& copy, const std::string& root) {
  if (copy.assets.empty()) return;
  const auto folder = fs::path(root) / Offline::kFolder;
  const auto dir = folder / ".movietv" / copy.assets;
  if (!directory(folder) || !directory(dir.parent_path()) || !directory(dir)) return;
  for (const auto& [id, name] : copy.captions) ::unlink((dir / name).c_str());
  if (!copy.poster.empty()) ::unlink((dir / copy.poster).c_str());
  ::rmdir(dir.c_str());
}

std::optional<MovieTvError> storeAssets(MovieTvCopy& copy, const std::string& root,
                                       const MovieTvOriginal& original, const MovieTvView::Connected& connection,
                                       MovieTvBrowse::Cancel cancel) {
  using Reason = MovieTvError::Reason;
  const auto& title = original.title;
  const auto* version = title.version(copy.version.id);
  const auto* item = version ? title.playItem(*version) : nullptr;
  if (!item || item->id != copy.item.id || version->parts.size() != 1) return MovieTvError{Reason::NoVersions};
  MovieTvSubtitle::Budget budget;
  auto file = original.file;
  for (bool selected : {true, false}) {
    for (const auto& t : version->parts.front().tracks) {
      if (cancel) return MovieTvError{Reason::Unreachable};
      if (!t.external || t.selected != selected || t.type != MovieTvTrack::Type::Subtitle) continue;
      file.path = t.reference;
      auto sub = file.path.empty() ? nullptr : MovieTvSubtitle::open(file, t.codec, cancel, budget);
      if (!sub) {
        if (selected) return MovieTvError{Reason::TrackUnavailable};
        continue;
      }
      std::ifstream in(sub->path(), std::ios::binary);
      std::string bytes(std::istreambuf_iterator<char>(in), {});
      if (bytes.empty() || in.bad() || !newDirectory(copy, root)) return MovieTvError{Reason::SaveFailed};
      copy.captions[t.id] = std::to_string(copy.captions.size()) + extension(t.codec);
      if (!replaceFile(copy.captionPath(root, t.id), bytes, true)) return MovieTvError{Reason::SaveFailed};
    }
  }
  auto& tracks = copy.version.parts.front().tracks;
  tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&](const auto& t) {
    return t.external && (t.type != MovieTvTrack::Type::Subtitle || !copy.captions.count(t.id));
  }), tracks.end());
  if (!cancel && connection.picture && !item->poster.empty()) {
    const auto bytes = connection.picture(item->poster, 360, 540, cancel);
    std::vector<uint32_t> pixels;
    int w, h;
    if (!cancel && !bytes.empty() && bytes.size() <= (1u << 20) && decodePreviewJpeg(bytes, pixels, w, h)) {
      if (!newDirectory(copy, root)) return MovieTvError{Reason::SaveFailed};
      copy.poster = "poster.jpg";
      if (!replaceFile(copy.posterPath(root), bytes, true)) return MovieTvError{Reason::SaveFailed};
    }
  }
  return {};
}

}  // namespace movie_download
