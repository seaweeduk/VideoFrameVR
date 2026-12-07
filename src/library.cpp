#include "library.h"
#include "remote.h"

#include "file_util.h"
#include "location.h"
#include "library_schema.h"  // kLibrarySchema, made from library_schema.sql at build time
#include "oshash.h"
#include "app_dirs.h"
#include "range_fingerprint.h"
#include "server_json.h"
#include "sqlite_util.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <sys/stat.h>

namespace fs = std::filesystem;
using json = nlohmann::json;
using server_json::flag;
using server_json::number;

namespace {

// The schema version this build reads and writes.
constexpr int kSchemaVersion = 1;
// For later versions: the SQL that takes a library from version n - 1 to n.
const std::map<int, const char*> kMigrations = {};

constexpr int64_t kDay = 24 * 60 * 60;

int64_t now() { return static_cast<int64_t>(std::time(nullptr)); }

bool endsWith(const std::string& s, const char* tail) {
  const size_t n = std::char_traits<char>::length(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// The form a path is kept in: absolute and without "." or ".." steps. Paths
// from the file browser already are, and are taken as they are.
const fs::path workingDirectory = [] {
  std::error_code ec;
  return fs::current_path(ec);
}();

std::string normalPath(const std::string& path) {
  if (path.empty() || remote::isRemote(path)) return remote::lowerScheme(path);
  if (path[0] == '/' && path.find("//") == std::string::npos &&
      path.find("/./") == std::string::npos && path.find("/../") == std::string::npos &&
      (path.size() == 1 || path.back() != '/') && !endsWith(path, "/.") && !endsWith(path, "/.."))
    return path;
  if (fs::path(path).is_relative() && workingDirectory.empty()) return path;
  const fs::path absolute = workingDirectory / path;
  std::string normal = absolute.lexically_normal().string();
  if (normal.size() > 1 && normal.back() == '/') normal.pop_back();
  return normal;
}

std::string keyOf(const std::string& location) {
  return isStream(location) ? location : normalPath(location);
}

// Kept under its address (keyOf()), never as a file: a stream, or a
// browser's unfinished download, whose content and fingerprint change as it
// grows. It is never fingerprinted or matched by its size.
bool byAddress(const std::string& location) {
  return isStream(location) || isPartialDownload(location);
}

// ... and of those, what keeps its settings alone (addressPart()): a link
// or a partial download. A Stash scene is its file's video.
bool keptAlone(const std::string& location) {
  return isLink(location) || isPartialDownload(location);
}

json colourJson(const KeyColour& c) { return json::array({c.r, c.g, c.b}); }

// A colour stored by colourJson(): false (and `out` as it was) if there is none.
bool colourField(const json& object, const char* key, KeyColour& out) {
  const auto it = object.find(key);
  if (it == object.end() || !it->is_array() || it->size() != 3) return false;
  uint8_t c[3];
  for (int i = 0; i < 3; ++i) {
    const json& v = (*it)[i];
    if (!v.is_number_integer() || v.get<int>() < 0 || v.get<int>() > 255) return false;
    c[i] = static_cast<uint8_t>(v.get<int>());
  }
  out = {c[0], c[1], c[2]};
  return true;
}

// The viewpoint's keys, by ViewAxis.
const char* const kViewpointKeys[] = {"origin_forward", "origin_up", "origin_right"};
static_assert(std::size(kViewpointKeys) == kViewAxes, "a key per ViewAxis");

// Per-video settings as JSON, with only what differs from the defaults (so
// later defaults apply to the rest). "{}" means the defaults were chosen,
// unlike no settings at all, after which videos.conf may still have some.
// The enums are stored by number: new values go at the end (video_format.h).
std::string settingsJson(const VideoSettings& s) {
  json j = json::object();
  if (s.hasFormat) {
    json format = {{"projection", static_cast<int>(s.format.projection)},
                   {"stereo", static_cast<int>(s.format.stereo)}};
    if (s.format.packing != Packing::Auto) format["packing"] = static_cast<int>(s.format.packing);
    j["format"] = format;
  }
  if (s.brightness) j["brightness"] = s.brightness;
  if (s.contrast) j["contrast"] = s.contrast;
  if (s.saturation) j["saturation"] = s.saturation;
  if (s.balance.warmth) j["warmth"] = s.balance.warmth;
  if (s.balance.tint) j["tint"] = s.balance.tint;
  if (s.balance.exposure) j["exposure"] = s.balance.exposure;
  if (s.zoom != 1.0f) j["zoom"] = std::round(s.zoom * 1000.0) / 1000.0;
  for (int a = 0; a < kViewAxes; ++a)
    if (s.viewpoint.along[a] != 0) j[kViewpointKeys[a]] = s.viewpoint.along[a];
  // Kept off too once chosen by hand, so that it is not switched on by itself.
  if (s.passthroughChosen) j["passthrough"] = s.passthrough;
  if (s.greenCheckVersion > 0)
    j["green_check"] = {{"version", s.greenCheckVersion}, {"found", s.greenScreenFound}};
  if (s.fillCheckVersion > 0) {
    j["fill_check"] = {{"version", s.fillCheckVersion}, {"found", s.fillFound}};
    if (s.fillFound) j["fill_check"]["colour"] = colourJson(s.fillColour);
  }
  if (s.packedMask.has_value()) j["packed_mask"] = *s.packedMask;
  if (s.maskLayersVersion > 0 || s.maskLayersFound)
    j["mask_layers"] = {{"version", s.maskLayersVersion}, {"found", s.maskLayersFound}};
  if (s.secondLayerHidden) j["second_layer_hidden"] = true;
  if (s.formatCheckVersion > 0)
    j["format_check"] = {{"version", s.formatCheckVersion}, {"alike", s.eyesAlike}};
  if (const BarsCheck& b = s.barsCheck; b.version > 0)
    j["bars_check"] = {{"version", b.version}, {"width", b.width},  {"height", b.height},
                       {"rows", b.depths.rows},  {"columns", b.depths.columns}};
  if (s.opacity != 100) j["opacity"] = s.opacity;
  if (s.legacyTvGamma.has_value()) j["tv_gamma"] = *s.legacyTvGamma;
  if (s.volume >= 0) j["volume"] = s.volume;
  if (s.greenScreen != GreenScreen()) {
    const GreenScreen& g = s.greenScreen;
    const KeySliders& k = g.green;
    json key = {{"on", g.on},         {"strength", k.strength}, {"softness", k.softness},
                {"spill", k.spill},   {"shrink", k.shrink}};
    if (g.source != KeySource::Automatic) key["background"] = static_cast<int>(g.source);
    if (g.source == KeySource::Picked) key["picked"] = colourJson(g.picked);
    // The colour key's sliders where they differ from its defaults.
    const KeySliders& c = g.colour;
    const KeySliders d = GreenScreen().colour;
    json colour = json::object();
    if (c.strength != d.strength) colour["strength"] = c.strength;
    if (c.softness != d.softness) colour["softness"] = c.softness;
    if (c.spill != d.spill) colour["spill"] = c.spill;
    if (c.shrink != d.shrink) colour["shrink"] = c.shrink;
    if (!colour.empty()) key["colour_key"] = colour;
    j["green_screen"] = key;
  }
  if (s.hasFocus) {
    const FocusSettings& f = s.focus;
    j["focus"] = {{"mode", static_cast<int>(f.mode)}, {"distance_cm", f.distanceCm},
                  {"baseline_mm", f.baselineMm},      {"min_cm", f.minCm},
                  {"max_cm", f.maxCm},                {"speed", f.speed},
                  {"sensitivity", f.sensitivity},     {"accuracy", f.accuracy},
                  {"pitch_deg", f.pitchDeg},          {"yaw_deg", f.yawDeg}};
  }
  if (s.hasScreen) {
    auto mm = [](float v) { return std::round(v * 1000.0) / 1000.0; };
    j["screen"] = {{"distance_m", mm(s.screen.distance)}, {"height_m", mm(s.screen.height)},
                   {"curve", mm(s.screen.curve)}};
  }
  return j.dump();
}

bool parseSettings(const std::string& text, VideoSettings& s) {
  const json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return false;
  s = VideoSettings{};
  if (const auto format = j.find("format"); format != j.end() && format->is_object()) {
    const int projection = number(*format, "projection", 0), stereo = number(*format, "stereo", 0),
              packing = number(*format, "packing", 0);
    if (projection >= 0 && projection < static_cast<int>(Projection::kCount) && stereo >= 0 &&
        stereo < static_cast<int>(StereoLayout::kCount) && packing >= 0 &&
        packing < static_cast<int>(Packing::kCount)) {
      s.hasFormat = true;
      s.format.projection = static_cast<Projection>(projection);
      s.format.stereo = static_cast<StereoLayout>(stereo);
      s.format.packing = static_cast<Packing>(packing);
    }
  }
  s.brightness = number(j, "brightness", 0);
  s.contrast = number(j, "contrast", 0);
  s.saturation = number(j, "saturation", 0);
  s.balance.warmth = std::clamp(number(j, "warmth", 0), -100, 100);
  s.balance.tint = std::clamp(number(j, "tint", 0), -100, 100);
  s.balance.exposure = std::clamp(number(j, "exposure", 0), -100, 100);
  s.zoom = number(j, "zoom", 1.0f);
  for (int a = 0; a < kViewAxes; ++a)
    s.viewpoint.set(static_cast<ViewAxis>(a), number(j, kViewpointKeys[a], 0.0f));
  if (const auto p = j.find("passthrough"); p != j.end() && p->is_boolean()) {
    s.passthrough = p->get<bool>();
    s.passthroughChosen = true;  // (older versions stored it only when on)
  }
  if (const auto g = j.find("green_check"); g != j.end() && g->is_object()) {
    s.greenCheckVersion = number(*g, "version", 0);
    s.greenScreenFound = flag(*g, "found");
  }
  if (const auto fill = j.find("fill_check"); fill != j.end() && fill->is_object()) {
    s.fillCheckVersion = number(*fill, "version", 0);
    s.fillFound = flag(*fill, "found") && colourField(*fill, "colour", s.fillColour);
  }
  if (const auto mask = j.find("packed_mask"); mask != j.end() && mask->is_boolean())
    s.packedMask = mask->get<bool>();
  if (const auto layers = j.find("mask_layers"); layers != j.end() && layers->is_object()) {
    s.maskLayersVersion = number(*layers, "version", 0);
    s.maskLayersFound = flag(*layers, "found");
  }
  if (const auto check = j.find("format_check"); check != j.end() && check->is_object()) {
    s.formatCheckVersion = number(*check, "version", 0);
    s.eyesAlike = flag(*check, "alike");
  }
  if (const auto bars = j.find("bars_check"); bars != j.end() && bars->is_object()) {
    BarsCheck& b = s.barsCheck;
    b.version = number(*bars, "version", 0);
    b.width = number(*bars, "width", 0);
    b.height = number(*bars, "height", 0);
    b.depths = {number(*bars, "rows", 0), number(*bars, "columns", 0)};
  }
  if (const auto hidden = j.find("second_layer_hidden"); hidden != j.end() && hidden->is_boolean())
    s.secondLayerHidden = hidden->get<bool>();
  s.opacity = std::clamp(number(j, "opacity", 100), 0, 100);
  if (const auto tv = j.find("tv_gamma"); tv != j.end() && tv->is_boolean())
    s.legacyTvGamma = tv->get<bool>();
  s.volume = number(j, "volume", -1);
  if (const auto key = j.find("green_screen"); key != j.end() && key->is_object()) {
    GreenScreen& g = s.greenScreen;
    g.on = flag(*key, "on");
    const int source = number(*key, "background", 0);
    if (source > 0 && source < static_cast<int>(KeySource::kCount))
      g.source = static_cast<KeySource>(source);
    if (g.source == KeySource::Picked && !colourField(*key, "picked", g.picked))
      g.source = KeySource::Automatic;
    auto sliders = [](const json& object, KeySliders& k) {
      k.strength = number(object, "strength", k.strength);
      k.softness = number(object, "softness", k.softness);
      k.spill = number(object, "spill", k.spill);
      k.shrink = number(object, "shrink", k.shrink);
    };
    sliders(*key, g.green);
    if (const auto c = key->find("colour_key"); c != key->end() && c->is_object())
      sliders(*c, g.colour);
  }
  if (const auto focus = j.find("focus"); focus != j.end() && focus->is_object()) {
    FocusSettings f;
    const int mode = number(*focus, "mode", static_cast<int>(f.mode));
    if (mode >= 0 && mode < static_cast<int>(FocusMode::kCount))
      f.mode = static_cast<FocusMode>(mode);
    f.distanceCm = number(*focus, "distance_cm", f.distanceCm);
    f.baselineMm = number(*focus, "baseline_mm", f.baselineMm);
    f.minCm = number(*focus, "min_cm", f.minCm);
    f.maxCm = number(*focus, "max_cm", f.maxCm);
    f.speed = number(*focus, "speed", f.speed);
    f.sensitivity = number(*focus, "sensitivity", f.sensitivity);
    f.accuracy = number(*focus, "accuracy", f.accuracy);
    f.pitchDeg = number(*focus, "pitch_deg", f.pitchDeg);
    f.yawDeg = number(*focus, "yaw_deg", f.yawDeg);
    // Through the videos.conf form, which keeps each value in its range.
    s.hasFocus = parseFocusToken(focusToken(f), s.focus);
  }
  if (const auto screen = j.find("screen"); screen != j.end() && screen->is_object()) {
    ScreenSize size;
    size.distance = number(*screen, "distance_m", size.distance);
    size.height = number(*screen, "height_m", size.height);
    size.curve = number(*screen, "curve", size.curve);
    s.hasScreen = true;
    s.screen = size.clamped();
  }
  return true;
}

// Runs SQL without results; false (and logged) on an error.
bool exec(sqlite3* db, const char* sql) {
  if (sqlite::exec(db, sql)) return true;
  std::fprintf(stderr, "Library: %s\n", sqlite3_errmsg(db));
  return false;
}

}  // namespace

double resumePoint(double position, double duration) {
  if (!(position >= 10)) return -1;
  if (duration > 0 && (position > duration - 30 || position > duration * 0.98)) return -1;
  return position;
}

void LibraryChange::merge(const LibraryChange& later) {
  if (later.rating) {
    rating = true;
    ratingValue = later.ratingValue;
  }
  plays += later.plays;
  playedAt = std::max(playedAt, later.playedAt);
  if (later.resume) {
    resume = true;
    resumeSeconds = later.resumeSeconds;
  }
  if (later.duration) {
    duration = true;
    durationSeconds = later.durationSeconds;
  }
  settingsValue.take(later.settingsValue, later.settingsParts);
  settingsParts |= later.settingsParts;
  if (later.carryOver && !carryOver) {
    carryOver = true;
    carriedValue = later.carriedValue;
    carriedRecord = later.carriedRecord;
  }
}

VideoSettings LibraryChange::settingsOver(const VideoSettings* own, int64_t record) const {
  const bool carry = carryOver && (!carriedRecord || carriedRecord == record);
  VideoSettings s = own ? *own : carry ? carriedValue : VideoSettings{};
  s.take(settingsValue, settingsParts);
  return s;
}

namespace {

// What a change does to the record's own fields (not the settings).
void overlay(VideoRecord& r, const Library::Change& c) {
  if (c.rating) r.rating = c.ratingValue;
  if (c.plays) {
    r.playCount += c.plays;
    r.lastPlayedAt = std::max(r.lastPlayedAt, c.playedAt);
  }
  if (c.resume) r.resumeSeconds = c.resumeSeconds;
  if (c.duration) r.durationSeconds = c.durationSeconds;
}

}  // namespace

// The thread that owns the database connection and writes the changes,
// queued in order, a batch per transaction.
struct Library::Writer {
  struct VideoRow {
    int64_t id = 0;
    std::string oshash, streamKey;
    VideoRecord record;
    int64_t addedAt = 0;
    bool hasSettings = false;
    VideoSettings settings;  // made JSON on the writer thread
  };
  struct FileRow {
    std::string path;
    File file;
  };
  struct Op {
    enum Kind { PutVideo, PutFile, DropFile } kind;
    VideoRow video;
    FileRow file;
  };

  sqlite3* db = nullptr;
  sqlite3_stmt *putVideo = nullptr, *putFile = nullptr, *dropFile = nullptr;
  std::mutex mutex;
  std::condition_variable wake;
  std::vector<Op> queue;
  bool stop = false;
  std::thread thread;

  bool prepare() {
    return sqlite3_prepare_v2(
               db,
               "INSERT INTO videos (id, oshash, stream_key, rating, play_count, last_played_at, "
               "added_at, resume_seconds, duration_seconds, settings) "
               "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10) ON CONFLICT(id) DO UPDATE SET "
               "oshash = ?2, stream_key = ?3, rating = ?4, play_count = ?5, last_played_at = ?6, "
               "added_at = ?7, resume_seconds = ?8, duration_seconds = ?9, settings = ?10",
               -1, &putVideo, nullptr) == SQLITE_OK &&
           sqlite3_prepare_v2(
               db,
               "INSERT INTO files (path, folder, video_id, size, mtime, seen_at) "
               "VALUES (?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(path) DO UPDATE SET "
               "folder = ?2, video_id = ?3, size = ?4, mtime = ?5, seen_at = ?6",
               -1, &putFile, nullptr) == SQLITE_OK &&
           sqlite3_prepare_v2(db, "DELETE FROM files WHERE path = ?1", -1, &dropFile, nullptr) ==
               SQLITE_OK;
  }

  void push(Op op) {
    std::lock_guard<std::mutex> lock(mutex);
    queue.push_back(std::move(op));
    wake.notify_one();
  }

  // A batch that could not be saved (the disk full, say) goes back in front
  // of what came meanwhile and is tried again, after 1, 2, 4 ... 60 s. On
  // quitting it gets two more tries.
  void run() {
    std::unique_lock<std::mutex> lock(mutex);
    int failures = 0, triesAfterStop = 0;
    for (;;) {
      wake.wait(lock, [this] { return stop || !queue.empty(); });
      if (queue.empty()) return;  // stopped, all written
      std::vector<Op> batch;
      batch.swap(queue);
      lock.unlock();
      const bool saved = writeBatch(batch);
      lock.lock();
      if (saved) {
        if (failures) std::fprintf(stderr, "Library: changes saved again\n");
        failures = 0;
        continue;
      }
      queue.insert(queue.begin(), std::make_move_iterator(batch.begin()),
                   std::make_move_iterator(batch.end()));
      ++failures;
      if (stop && ++triesAfterStop >= 2) {
        std::fprintf(stderr, "Library: %zu changes could not be saved\n", queue.size());
        return;
      }
      const int seconds = std::min(60, 1 << std::min(failures - 1, 6));
      if (!stop) {
        std::fprintf(stderr, "Library: changes not saved; trying again in %d s\n", seconds);
        wake.wait_for(lock, std::chrono::seconds(seconds), [this] { return stop; });
      }
    }
  }

  // One transaction; false (and rolled back) if it could not be saved.
  bool writeBatch(const std::vector<Op>& batch) {
    bool saved = exec(db, "BEGIN");
    for (size_t i = 0; saved && i < batch.size(); ++i) saved = write(batch[i]);
    saved = saved && exec(db, "COMMIT");
    if (!saved && !sqlite3_get_autocommit(db)) sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    return saved;
  }

  // False if the change could not be saved now (it is tried again); one the
  // database refuses for good (it breaks a constraint) is logged and dropped.
  bool write(const Op& op) {
    sqlite3_stmt* st =
        op.kind == Op::PutVideo ? putVideo : op.kind == Op::PutFile ? putFile : dropFile;
    std::string settings, folder;
    auto text = [st](int i, const std::string& s) {
      if (s.empty()) sqlite3_bind_null(st, i);
      else sqlite3_bind_text(st, i, s.c_str(), static_cast<int>(s.size()), SQLITE_STATIC);
    };
    auto real = [st](int i, double v, bool null) {
      if (null) sqlite3_bind_null(st, i);
      else sqlite3_bind_double(st, i, v);
    };
    auto integer = [st](int i, int64_t v, bool null) {
      if (null) sqlite3_bind_null(st, i);
      else sqlite3_bind_int64(st, i, v);
    };
    if (op.kind == Op::PutVideo) {
      const VideoRow& v = op.video;
      const VideoRecord& r = v.record;
      if (v.hasSettings) settings = settingsJson(v.settings);
      integer(1, v.id, false);
      text(2, v.oshash);
      text(3, v.streamKey);
      real(4, r.rating, r.rating <= 0);
      integer(5, r.playCount, false);
      integer(6, r.lastPlayedAt, r.lastPlayedAt == 0);
      integer(7, v.addedAt, v.addedAt == 0);
      real(8, r.resumeSeconds, r.resumeSeconds < 0);
      real(9, r.durationSeconds, r.durationSeconds < 0);
      text(10, settings);
    } else {
      text(1, op.file.path);
      if (op.kind == Op::PutFile) {
        const File& f = op.file.file;
        folder = parentFolder(op.file.path);
        text(2, folder);
        integer(3, f.videoId, false);
        integer(4, static_cast<int64_t>(f.size), false);
        integer(5, f.mtime, false);
        integer(6, f.seenAt, false);
      }
    }
    const int result = sqlite3_step(st);
    bool done = result == SQLITE_DONE;
    if (!done) {
      std::fprintf(stderr, "Library: a change could not be saved (%s)\n", sqlite3_errmsg(db));
      const int kind = result & 0xff;
      done = kind == SQLITE_CONSTRAINT || kind == SQLITE_MISMATCH || kind == SQLITE_TOOBIG ||
             kind == SQLITE_RANGE;
    }
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return done;
  }

  ~Writer() {
    if (thread.joinable()) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        stop = true;
      }
      wake.notify_one();
      thread.join();
    }
    sqlite3_finalize(putVideo);
    sqlite3_finalize(putFile);
    sqlite3_finalize(dropFile);
    sqlite3_close(db);
  }
};

// The thread that reads files: stats and fingerprints. Detached, so that
// quitting never waits for a share that stopped answering; it only touches
// this, which it shares.
struct Library::Checker {
  struct Job {
    enum Kind { Resolve, Verify, Move, Prune } kind;
    std::string path;
    uint64_t size = 0;  // Verify: as recorded; Resolve: as listed with `oshash`
    int64_t mtime = 0;
    // Move: recorded files of the same size; Prune: the video's other files.
    std::vector<std::string> candidates;
    // Verify, Move: asked by lookup() for a file listed with this size and date.
    bool listed = false;
    uint64_t listedSize = 0;
    int64_t listedMtime = 0;
    // Resolve: the fingerprint known without reading the file, if it still
    // has the size and date it was listed with.
    std::string oshash;
    // Resolve: a file with a record, whose size and date are wanted if it
    // can't be read (handleResolved()).
    bool recorded = false;
  };
  struct Result {
    Job job;
    FileFingerprint print;  // no oshash: not read, or unreadable
    // Resolve, unreadable: its size and date, if it is there.
    std::optional<remote::Entry> unread;
    std::vector<std::string> gone;  // Move, Prune: candidates no longer there
    // Verify, Move: the file was fingerprinted, or found as recorded after all.
    bool decided = false;
  };

  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> urgent, background;  // urgent: files being played or rated
  std::vector<Result> results;
  bool stop = false;

  void push(Job job, bool now) {
    std::lock_guard<std::mutex> lock(mutex);
    (now ? urgent : background).push_back(std::move(job));
    wake.notify_one();
  }

  static void run(std::shared_ptr<Checker> self) {
    for (;;) {
      Job job;
      {
        std::unique_lock<std::mutex> lock(self->mutex);
        self->wake.wait(lock, [&] {
          return self->stop || !self->urgent.empty() || !self->background.empty();
        });
        if (self->stop) return;
        std::deque<Job>& from = self->urgent.empty() ? self->background : self->urgent;
        job = std::move(from.front());
        from.pop_front();
      }
      Result result;
      auto metadata = [](const std::string& path, remote::Entry& entry) {
        if (remote::isRemote(path)) return remote::stat(path, entry);
        struct stat st;
        if (::stat(path.c_str(), &st) == 0) {
          entry.size = st.st_size;
          entry.modified = st.st_mtime;
          return remote::Status::Ok;
        }
        return errno == ENOENT || errno == ENOTDIR ? remote::Status::Missing : remote::Status::Offline;
      };
      remote::Entry st;
      switch (job.kind) {
        case Job::Resolve:
          if (!job.oshash.empty() && metadata(job.path, st) == remote::Status::Ok &&
              st.size == job.size && st.modified == job.mtime)
            result.print = {job.oshash, job.size, job.mtime};
          else
            result.print = fingerprintFile(job.path);
          // Those of the file it opened, else of what is at the path.
          if (result.print.oshash.empty() && job.recorded) {
            if (result.print.size > 0) {
              result.unread.emplace();
              result.unread->size = result.print.size;
              result.unread->modified = result.print.mtime;
            } else if (metadata(job.path, st) == remote::Status::Ok)
              result.unread = st;
          }
          break;
        case Job::Verify:
          if (metadata(job.path, st) != remote::Status::Ok) break;
          if (st.size != job.size || st.modified != job.mtime)
            result.print = fingerprintFile(job.path);
          else
            result.decided = true;  // as recorded after all
          break;
        case Job::Move:
        case Job::Prune:
          for (const std::string& path : job.candidates)
            if (metadata(path, st) == remote::Status::Missing)
              result.gone.push_back(path);
          // A moved file, or a copy of a recorded one: the size alone can't
          // tell, the fingerprint does.
          if (job.kind == Job::Move) result.print = fingerprintFile(job.path);
          break;
      }
      if (!result.print.oshash.empty()) result.decided = true;
      result.job = std::move(job);
      std::lock_guard<std::mutex> lock(self->mutex);
      self->results.push_back(std::move(result));
    }
  }
};

Library::Library() = default;

Library::~Library() {
  if (checker_) {
    // Changes to files new to the library wait for their fingerprints.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    auto anyReading = [this] {
      return std::any_of(unresolved_.begin(), unresolved_.end(), [](const auto& u) {
        return u.second.stage == Resolution::Stage::Reading;
      });
    };
    while (anyReading() && std::chrono::steady_clock::now() < until) {
      poll();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    poll();
    if (openLink_) close(openLink_->address);
    const size_t lost = std::count_if(unresolved_.begin(), unresolved_.end(),
                                      [](const auto& u) { return !u.second.waiting.empty(); });
    if (lost)
      std::fprintf(stderr, "Library: changes to %zu new files not saved (not readable)\n", lost);
    {
      std::lock_guard<std::mutex> lock(checker_->mutex);
      checker_->stop = true;
    }
    checker_->wake.notify_one();
  }
  writer_.reset();  // writes what is queued
}

bool Library::load() {
  const auto start = std::chrono::steady_clock::now();
  const fs::path dir = dataDir();
  std::error_code ec;
  fs::create_directories(dir, ec);
  sqlite3* db = nullptr;
  auto fail = [&db](const std::string& why) {
    std::fprintf(stderr, "Library: %s; running without it\n", why.c_str());
    sqlite3_close(db);
    return false;
  };
  if (sqlite3_open_v2((dir / "library.db").c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                      nullptr) != SQLITE_OK)
    return fail("library.db could not be opened");
  // Held for the whole session: a second instance (or the importer) would
  // work from its own copy and overwrite this one's changes.
  sqlite3_busy_timeout(db, 200);
  if (!exec(db, "PRAGMA locking_mode = EXCLUSIVE") || !exec(db, "BEGIN EXCLUSIVE") ||
      !exec(db, "COMMIT"))
    return fail(sqlite3_errcode(db) == SQLITE_BUSY
                    ? "library.db is in use (by another VideoFrameVR or the importer)"
                    : "library.db is not readable");
  if (!exec(db, "PRAGMA journal_mode = WAL") || !exec(db, "PRAGMA synchronous = NORMAL") ||
      !exec(db, "PRAGMA foreign_keys = ON"))
    return fail("library.db could not be set up");

  auto scalar = [db](const char* sql, std::string& value) {
    sqlite3_stmt* st = nullptr;
    bool found = false;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW) {
      const unsigned char* text = sqlite3_column_text(st, 0);
      value = text ? reinterpret_cast<const char*>(text) : "";
      found = true;
    }
    sqlite3_finalize(st);
    return found;
  };
  std::string value;
  if (!scalar("SELECT count(*) FROM sqlite_master", value))
    return fail("library.db is not readable");
  if (value == "0") {
    if (!exec(db, "BEGIN") || !exec(db, kLibrarySchema) || !exec(db, "COMMIT"))
      return fail("library.db could not be created");
    std::printf("Library: new\n");
  }
  if (!scalar("SELECT value FROM meta WHERE key = 'schema_version'", value))
    return fail("library.db is not a VideoFrameVR library");
  int version = std::atoi(value.c_str());
  if (version > kSchemaVersion)
    return fail("library.db is from a newer VideoFrameVR (version " + std::to_string(version) +
                ", this one knows " + std::to_string(kSchemaVersion) + ")");
  if (version < 1) return fail("library.db has no valid version");
  if (version < kSchemaVersion) {
    const fs::path backup = dir / ("library.db.bak-v" + std::to_string(version));
    FILE* file = std::fopen(backup.c_str(), "wx");
    if (!file && (errno != EEXIST || !fs::is_regular_file(backup, ec)))
      return fail("library.db backup failed; not migrating");
    if (file) {
      std::fclose(file);
      char* sql = sqlite3_mprintf("VACUUM INTO %Q", backup.c_str());
      const bool saved = sql && exec(db, sql);
      sqlite3_free(sql);
      if (!saved) {
        fs::remove(backup, ec);
        return fail("library.db backup failed; not migrating");
      }
    }
  }
  for (; version < kSchemaVersion; ++version) {
    const auto migration = kMigrations.find(version + 1);
    const std::string bump = "UPDATE meta SET value = '" + std::to_string(version + 1) +
                             "' WHERE key = 'schema_version'";
    if (migration == kMigrations.end() || !exec(db, "BEGIN") || !exec(db, migration->second) ||
        !exec(db, bump.c_str()) || !exec(db, "COMMIT"))
      return fail("library.db could not be brought up to date");
    std::printf("Library: updated to version %d\n", version + 1);
  }

  sqlite3_stmt* st = nullptr;
  int badSettings = 0;
  if (sqlite3_prepare_v2(db,
                         "SELECT id, oshash, stream_key, rating, play_count, last_played_at, "
                         "added_at, resume_seconds, duration_seconds, settings FROM videos",
                         -1, &st, nullptr) != SQLITE_OK)
    return fail("library.db is not readable");
  auto textAt = [&st](int i) {
    const unsigned char* text = sqlite3_column_text(st, i);
    return text ? std::string(reinterpret_cast<const char*>(text)) : std::string();
  };
  auto isNull = [&st](int i) { return sqlite3_column_type(st, i) == SQLITE_NULL; };
  while (sqlite3_step(st) == SQLITE_ROW) {
    Video v;
    VideoRecord& r = v.record;
    r.id = sqlite3_column_int64(st, 0);
    v.oshash = textAt(1);
    v.streamKey = textAt(2);
    r.rating = isNull(3) ? 0.0f : static_cast<float>(sqlite3_column_double(st, 3));
    r.playCount = sqlite3_column_int(st, 4);
    r.lastPlayedAt = sqlite3_column_int64(st, 5);
    v.addedAt = sqlite3_column_int64(st, 6);
    r.resumeSeconds = isNull(7) ? -1 : sqlite3_column_double(st, 7);
    r.durationSeconds = isNull(8) ? -1 : sqlite3_column_double(st, 8);
    if (!isNull(9)) {
      v.hasSettings = parseSettings(textAt(9), v.settings);
      badSettings += !v.hasSettings;
    }
    lastId_ = std::max(lastId_, r.id);
    if (!v.oshash.empty()) byHash_[v.oshash] = r.id;
    else if (!v.streamKey.empty()) byStream_[v.streamKey] = r.id;
    videos_[r.id] = std::move(v);
  }
  sqlite3_finalize(st);
  if (sqlite3_prepare_v2(db, "SELECT path, video_id, size, mtime, seen_at FROM files", -1, &st,
                         nullptr) != SQLITE_OK)
    return fail("library.db is not readable");
  while (sqlite3_step(st) == SQLITE_ROW) {
    File f;
    f.videoId = sqlite3_column_int64(st, 1);
    f.size = static_cast<uint64_t>(sqlite3_column_int64(st, 2));
    f.mtime = sqlite3_column_int64(st, 3);
    f.seenAt = sqlite3_column_int64(st, 4);
    if (videos_.count(f.videoId)) indexFile(normalPath(textAt(0)), f);
  }
  sqlite3_finalize(st);
  if (badSettings) std::fprintf(stderr, "Library: settings of %d videos unreadable\n", badSettings);

  writer_ = std::make_unique<Writer>();
  writer_->db = db;
  if (!writer_->prepare()) {
    std::fprintf(stderr, "Library: %s; running without it\n", sqlite3_errmsg(db));
    writer_.reset();  // closes the database
    videos_.clear();
    byHash_.clear();
    byStream_.clear();
    files_.clear();
    bySize_.clear();
    return false;
  }
  writer_->thread = std::thread([w = writer_.get()] { w->run(); });
  checker_ = std::make_shared<Checker>();
  std::thread(Checker::run, checker_).detach();
  available_ = true;
  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::printf("Library: %zu videos, %zu files (%.0f ms)\n", videos_.size(), files_.size(), ms);
  return true;
}

bool Library::poll() {
  if (!checker_) return false;
  const uint64_t before = generation_;
  takeLinkPrint();
  std::vector<Checker::Result> results;
  {
    std::lock_guard<std::mutex> lock(checker_->mutex);
    results.swap(checker_->results);
  }
  for (const Checker::Result& r : results) {
    const Checker::Job& job = r.job;
    const FileFingerprint& p = r.print;
    if (job.listed) {
      // Listing the folder again checks it again, unless this settled it.
      checking_.erase(job.path);
      if (r.decided) checked_[job.path] = {job.listedSize, job.listedMtime};
    }
    switch (job.kind) {
      case Checker::Job::Resolve:
        handleResolved(job.path, p, r.unread);
        break;
      case Checker::Job::Verify:
        if (!p.oshash.empty()) handleVerified(job.path, p.oshash, p.size, p.mtime);
        break;
      case Checker::Job::Move:
        if (!p.oshash.empty()) handleMoved(job.path, p.oshash, p.size, p.mtime, r.gone);
        break;
      case Checker::Job::Prune: dropGoneFiles(job.path, r.gone); break;
    }
  }
  return generation_ != before;
}

// The open link's fingerprint has come. With one, the link is its
// content's video until it closes, and what waited is that video's; without
// one, it is its address's, which keeps what waited by its rule.
void Library::takeLinkPrint() {
  if (!openLink_) return;
  Fingerprinting* fingerprinting = std::get_if<Fingerprinting>(&openLink_->by);
  if (!fingerprinting || fingerprinting->print.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return;
  const FileFingerprint print = fingerprinting->print.get();
  const std::string& link = openLink_->address;
  Change c = fingerprinting->waiting;
  ++generation_;
  if (print.oshash.empty()) {
    std::printf("Library: the link is kept by its address (no fingerprint)\n");
    openLink_->by = ByAddress{};
  } else {
    const auto same = byHash_.find(print.oshash);
    std::printf("Library: the link recognised by its content%s\n",
                same != byHash_.end() ? ", a video the library has" : "");
    // Settings kept under its address carry over once to a content without
    // any; the address's row stays as it is.
    const auto address = byStream_.find(link);
    if (address != byStream_.end() && videos_.at(address->second).hasSettings &&
        (same == byHash_.end() || !videos_.at(same->second).hasSettings)) {
      Change carried;
      carried.carryOver = true;
      carried.carriedValue = videos_.at(address->second).settings;
      carried.merge(c);
      c = carried;
    }
    located_[link] = print.oshash;
    openLink_->by = ByContent{};
  }
  // A link that never played and was never changed leaves no row.
  if (!c.empty()) change(link, c);
}

// Files the library did not know (opened, rated or played) get their record
// here, or in handleMoved(); its changes waiting meanwhile apply then, in
// the order they were made, before any that follow.
void Library::link(const std::string& path, const File& file) {
  unindexFile(path);
  indexFile(path, file);
  writeFile(path);
  settle(path);
}

// What waits for a file's fingerprint gets `c`; its fingerprint is read,
// unless it is on the way.
void Library::resolve(const std::string& path, const Change& c) {
  const auto [it, added] = unresolved_.try_emplace(path);
  Resolution& r = it->second;
  r.waiting.merge(c);
  if (added || !c.empty()) ++generation_;  // record() shows it already
  if (!added && r.stage == Resolution::Stage::Reading) return;
  r.stage = Resolution::Stage::Reading;
  Checker::Job job{Checker::Job::Resolve, path, 0, 0, {}};
  job.recorded = files_.count(path) > 0;
  if (const auto known = knownPrints_.find(path); known != knownPrints_.end()) {
    job.oshash = known->second.oshash;
    job.size = known->second.size;
    job.mtime = known->second.mtime;
  }
  checker_->push(std::move(job), true);
}

// The file (in files_) has its record: what waited for it applies.
void Library::settle(const std::string& path) {
  const auto it = unresolved_.find(path);
  if (it == unresolved_.end()) return;
  const Change c = it->second.waiting;
  unresolved_.erase(it);
  apply(files_.at(path).videoId, c);
}

bool Library::reading(const std::string& path) const {
  const auto it = unresolved_.find(path);
  return it != unresolved_.end() && it->second.stage == Resolution::Stage::Reading;
}

// A file opened, rated or played that the library did not know: its record
// is the one with the same content (a copy, or a moved file), else a new one.
// A known file opened again keeps its record if it is the same content, or
// takes that of its new content.
void Library::handleResolved(const std::string& path, const FileFingerprint& print,
                             const std::optional<remote::Entry>& unread) {
  const auto waiting = unresolved_.find(path);
  // Found by listing its folder meanwhile: its changes went with it.
  if (waiting == unresolved_.end()) return;
  if (print.oshash.empty()) {
    // Unreadable, but as recorded: a known file keeps its record, as a
    // folder listing would show it.
    const auto file = files_.find(path);
    if (file != files_.end() && unread && !unread->folder && unread->size > 0 && unread->modified != 0 &&
        unread->size == file->second.size && unread->modified == file->second.mtime) {
      std::fprintf(stderr,
                   "Library: a file could not be read for its fingerprint; unchanged, it keeps "
                   "its record\n");
      settle(path);
      ++generation_;
      return;
    }
    // Its changes stay waiting: the next one tries again.
    std::fprintf(stderr, "Library: a file could not be read for its fingerprint\n");
    waiting->second.stage = Resolution::Stage::Failed;
    return;
  }
  int64_t id;
  if (const auto same = byHash_.find(print.oshash); same != byHash_.end()) {
    id = same->second;
    // A moved file opened before its folder was listed: the paths it had
    // before are dropped if they are gone, in the background.
    Checker::Job job{Checker::Job::Prune, path, 0, 0, {}};
    for (const auto& [other, file] : files_)
      if (file.videoId == id) job.candidates.push_back(other);
    checker_->push(std::move(job), false);
  } else {
    id = addVideo(print.oshash, "");
  }
  link(path, {id, print.size, print.mtime, now()});
  ++generation_;
}

// A changed file belongs to the record for its new content. The old record
// and its other paths keep their history and settings.
void Library::handleVerified(const std::string& path, const std::string& oshash, uint64_t size,
                             int64_t mtime) {
  const auto waiting = unresolved_.find(path);
  const bool settles = waiting != unresolved_.end();
  if (settles) {
    switch (waiting->second.stage) {
      case Resolution::Stage::Reading: return;  // an open has its own fingerprint on the way
      case Resolution::Stage::Failed: break;    // its own could not be read: this one settles it
    }
  }
  const auto it = files_.find(path);
  if (it == files_.end()) return;
  File f = it->second;
  const int64_t id = f.videoId;
  f.size = size;
  f.mtime = mtime;
  f.seenAt = now();
  const auto same = byHash_.find(oshash);
  f.videoId = same != byHash_.end() ? same->second : addVideo(oshash, "");
  link(path, f);
  if (f.videoId != id || settles) ++generation_;
}

// An unknown file the size of a recorded one: if it has the content of a
// recorded video, it is that video, moved (or a copy of it).
void Library::handleMoved(const std::string& path, const std::string& oshash, uint64_t size,
                          int64_t mtime, const std::vector<std::string>& gone) {
  if (files_.count(path)) return;
  const auto same = byHash_.find(oshash);
  if (same == byHash_.end()) return;  // not a recorded video: stays unknown
  link(path, {same->second, size, mtime, now()});
  std::printf("Library: %s\n",
              dropGoneFiles(path, gone) ? "a moved video found again" : "a copy of a video found");
  ++generation_;
}

// Forgets those of `gone` that were files of the same video as `path`.
bool Library::dropGoneFiles(const std::string& path, const std::vector<std::string>& gone) {
  const auto at = files_.find(path);
  if (at == files_.end()) return false;
  const int64_t id = at->second.videoId;
  bool dropped = false;
  for (const std::string& old : gone) {
    const auto it = files_.find(old);
    if (it == files_.end() || it->second.videoId != id) continue;
    unindexFile(old);
    writeDroppedFile(old);
    dropped = true;
  }
  return dropped;
}

std::vector<VideoRecord> Library::lookup(const std::vector<FolderListing::Entry>& entries) {
  std::vector<VideoRecord> records(entries.size());
  if (!available_) return records;
  const int64_t time = now();
  for (size_t i = 0; i < entries.size(); ++i) {
    const FolderListing::Entry& e = entries[i];
    if (e.directory) continue;
    if (byAddress(e.path)) {
      records[i] = record(e.path);
      continue;
    }
    const std::string path = normalPath(e.path);
    const bool detailsKnown = e.size != 0 && e.modified != 0;
    if (const auto waiting = unresolved_.find(path); waiting != unresolved_.end()) {
      overlay(records[i], waiting->second.waiting);
      if (files_.count(path)) continue;
    }
    const auto it = files_.find(path);
    if (it != files_.end()) {
      File& f = it->second;
      records[i] = videos_.at(f.videoId).record;
      if (!detailsKnown) continue;
      if (e.size != f.size || e.modified != f.mtime) {
        if (!checkDue(path, e)) continue;
        Checker::Job job{Checker::Job::Verify, path, f.size, f.mtime, {}};
        job.listed = true;
        job.listedSize = e.size;
        job.listedMtime = e.modified;
        checker_->push(std::move(job), false);
      } else if (time - f.seenAt > kDay) {
        f.seenAt = time;
        writeFile(path);
      }
      continue;
    }
    // Unknown: only a file the size of a recorded one can be a recorded
    // video, moved or copied here.
    if (!detailsKnown || reading(path)) continue;
    if (fingerprintSource_ && takeKnownFingerprint(path, e)) {
      if (const auto found = files_.find(path); found != files_.end())
        records[i] = videos_.at(found->second.videoId).record;
      continue;
    }
    const auto sameSize = bySize_.equal_range(e.size);
    if (sameSize.first == sameSize.second || !checkDue(path, e)) continue;
    Checker::Job job{Checker::Job::Move, path, 0, 0, {}};
    for (auto s = sameSize.first; s != sameSize.second; ++s) job.candidates.push_back(s->second);
    job.listed = true;
    job.listedSize = e.size;
    job.listedMtime = e.modified;
    checker_->push(std::move(job), false);
  }
  return records;
}

// An unknown listed file whose fingerprint the source knows: a recorded
// video's file moved or copied here becomes its file at once (its other
// files that are gone are dropped in the background, a stat each); any
// other is no recorded video, so it isn't read to find out. False if the
// source doesn't know it.
bool Library::takeKnownFingerprint(const std::string& path, const FolderListing::Entry& e) {
  const auto checked = checked_.find(path);
  if (checked != checked_.end() && checked->second == std::make_pair(e.size, e.modified)) return true;
  const std::string oshash = fingerprintSource_(path, e.size, e.modified);
  if (oshash.empty()) return false;
  checked_[path] = {e.size, e.modified};
  knownPrints_[path] = {oshash, e.size, e.modified};
  const auto same = byHash_.find(oshash);
  if (same == byHash_.end()) return true;
  Checker::Job job{Checker::Job::Prune, path, 0, 0, {}};
  for (const auto& [other, file] : files_)
    if (file.videoId == same->second) job.candidates.push_back(other);
  link(path, {same->second, e.size, e.modified, now()});
  checker_->push(std::move(job), false);
  std::printf("Library: a moved or copied video found by its known fingerprint\n");
  ++generation_;
  return true;
}

// Whether a listed file is to be checked in the background: not while it
// is, and once a session for each size and date it is listed with (unless
// the check could not tell, e.g. the file was not readable).
bool Library::checkDue(const std::string& path, const FolderListing::Entry& e) {
  if (checking_.count(path)) return false;
  const auto checked = checked_.find(path);
  if (checked != checked_.end() && checked->second == std::make_pair(e.size, e.modified))
    return false;
  checking_.insert(path);
  return true;
}

const Library::Video* Library::videoAt(const std::string& key, bool stream) const {
  if (waitingFor(key, stream)) return nullptr;
  if (stream) {
    if (const auto located = located_.find(key); located != located_.end()) {
      const auto it = byHash_.find(located->second);
      return it != byHash_.end() ? &videos_.at(it->second) : nullptr;
    }
    const auto it = byStream_.find(key);
    return it != byStream_.end() ? &videos_.at(it->second) : nullptr;
  }
  const auto it = files_.find(key);
  return it != files_.end() ? &videos_.at(it->second.videoId) : nullptr;
}

// The changes waiting for a file's fingerprint, or for the awaited link's.
const Library::Change* Library::waitingFor(const std::string& key, bool stream) const {
  if (stream) {
    if (!openLink_ || openLink_->address != key) return nullptr;
    const Fingerprinting* fingerprinting = std::get_if<Fingerprinting>(&openLink_->by);
    return fingerprinting ? &fingerprinting->waiting : nullptr;
  }
  const auto it = unresolved_.find(key);
  return it != unresolved_.end() ? &it->second.waiting : nullptr;
}

VideoRecord Library::record(const std::string& location) const {
  VideoRecord r;
  if (!available_ || location.empty()) return r;
  const std::string key = keyOf(location);
  if (const Video* v = videoAt(key, byAddress(location))) return v->record;
  if (const Change* waiting = waitingFor(key, byAddress(location))) overlay(r, *waiting);
  return r;
}

bool Library::known(const std::string& location) const {
  return available_ && !location.empty() && videoAt(keyOf(location), byAddress(location)) != nullptr;
}

bool Library::awaited(const std::string& location) const {
  if (!available_ || location.empty()) return false;
  return keptAlone(location) ? waitingFor(keyOf(location), true) != nullptr : !known(location);
}

int64_t Library::addedAt(int64_t id) const {
  const auto it = videos_.find(id);
  return available_ && it != videos_.end() ? it->second.addedAt : 0;
}

VideoRecord Library::video(int64_t id) const {
  const auto it = videos_.find(id);
  return available_ && it != videos_.end() ? it->second.record : VideoRecord{};
}

bool Library::settings(const std::string& location, VideoSettings& settings) const {
  if (!available_ || location.empty()) return false;
  const std::string key = keyOf(location);
  if (const Video* v = videoAt(key, byAddress(location))) {
    if (!v->hasSettings) return false;
    settings = v->settings;
    return true;
  }
  const Change* waiting = waitingFor(key, byAddress(location));
  if (!waiting) return false;
  // The awaited link is its address's until the answer, with what waits
  // over that.
  const Video* address = nullptr;
  if (const auto row = byAddress(location) ? byStream_.find(key) : byStream_.end();
      row != byStream_.end() && videos_.at(row->second).hasSettings)
    address = &videos_.at(row->second);
  if (!address && !waiting->settingsParts && (!waiting->carryOver || waiting->carriedRecord))
    return false;
  settings = waiting->settingsOver(address ? &address->settings : nullptr);
  return true;
}

std::unordered_map<std::string, std::optional<VideoFormat>> Library::formatsByHash() const {
  std::unordered_map<std::string, std::optional<VideoFormat>> formats;
  if (!available_) return formats;
  for (const auto& [id, v] : videos_)
    if (!v.oshash.empty())
      formats.emplace(v.oshash, v.hasSettings && v.settings.hasFormat
                                    ? std::optional<VideoFormat>(v.settings.format)
                                    : std::nullopt);
  return formats;
}

bool Library::videoByHash(const std::string& oshash, VideoRecord& record,
                          std::optional<VideoFormat>& format) const {
  if (!available_) return false;
  const auto it = byHash_.find(oshash);
  if (it == byHash_.end()) return false;
  const Video& v = videos_.at(it->second);
  record = v.record;
  format = v.hasSettings && v.settings.hasFormat ? std::optional<VideoFormat>(v.settings.format)
                                                  : std::nullopt;
  return true;
}

std::string Library::oshashOf(const std::string& location) const {
  if (!available_ || location.empty()) return {};
  if (const auto located = located_.find(location); located != located_.end())
    return located->second;
  if (byAddress(location)) return {};
  const Video* v = videoAt(normalPath(location), false);
  return v ? v->oshash : std::string();
}

void Library::addCopy(const std::string& location, const std::string& oshash, uint64_t size,
                      int64_t mtime) {
  if (!available_ || oshash.empty()) return;
  const std::string path = normalPath(location);
  const auto same = byHash_.find(oshash);
  link(path, {same != byHash_.end() ? same->second : addVideo(oshash, ""), size, mtime, now()});
  checked_[path] = {size, mtime};
  ++generation_;
}

void Library::forgetFile(const std::string& location) {
  if (!available_ || byAddress(location)) return;
  const std::string path = normalPath(location);
  if (!files_.count(path)) return;
  unindexFile(path);
  writeDroppedFile(path);
  checked_.erase(path);
  ++generation_;
}

void Library::locate(const std::string& location, const std::string& oshash) {
  if (available_ && !location.empty() && !oshash.empty()) located_[location] = oshash;
}

std::vector<std::pair<std::string, VideoRecord>> Library::ratedOrPlayed() const {
  std::vector<std::pair<std::string, VideoRecord>> list;
  if (!available_) return list;
  for (const auto& [id, v] : videos_)
    if (!v.oshash.empty() && (v.record.rating > 0 || v.record.playCount > 0))
      list.emplace_back(v.oshash, v.record);
  return list;
}

void Library::open(const std::string& location) {
  if (available_ && openLink_) close(openLink_->address);
  if (available_ && isLink(location)) {
    if (!isHttpLink(location)) return;  // nothing to find: its address's
    ++generation_;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    std::packaged_task<FileFingerprint()> task(
        [location, cancel] { return linkFingerprint(location, *cancel); });
    openLink_ = OpenLink{location, Fingerprinting{task.get_future(), cancel, {}}};
    std::thread(std::move(task)).detach();
    return;
  }
  // A path is only a cache: even a same-size, same-date replacement must
  // resolve before its settings, resume or new plays can use the record.
  if (available_ && !location.empty() && !byAddress(location)) {
    const std::string path = normalPath(location);
    knownPrints_.erase(path);
    resolve(path, Change{});
    return;
  }
  change(location, Change{});
}

void Library::close(const std::string& location) {
  if (!openLink_ || location != openLink_->address) return;
  const std::string link = openLink_->address;  // `location` may be it
  std::optional<Change> waited;
  if (const Fingerprinting* fingerprinting = std::get_if<Fingerprinting>(&openLink_->by)) {
    *fingerprinting->cancel = true;  // its thread ends at its next check
    waited = fingerprinting->waiting;
  }
  openLink_.reset();
  located_.erase(link);
  ++generation_;
  if (waited) change(link, *waited);  // its address's now
}

namespace {

Library::Change ratingChange(float rating) {
  Library::Change c;
  c.rating = true;
  c.ratingValue = rating <= 0 ? 0.0f : std::clamp(std::round(rating * 2.0f) / 2.0f, 0.5f, 5.0f);
  return c;
}

// What a link's address keeps of a change: its settings.
Library::Change addressPart(Library::Change c) {
  c.rating = false;
  c.plays = 0;
  c.resume = false;
  c.duration = false;
  return c;
}

}  // namespace

void Library::setRating(const std::string& location, float rating) {
  change(location, ratingChange(rating));
}

void Library::setRating(int64_t id, float rating) {
  if (available_ && videos_.count(id)) apply(id, ratingChange(rating));
}

void Library::recordPlay(const std::string& location, int64_t when) {
  Change c;
  c.plays = 1;
  c.playedAt = when > 0 ? when : now();
  change(location, c);
}

void Library::setResume(const std::string& location, double seconds) {
  Change c;
  c.resume = true;
  c.resumeSeconds = seconds >= 0 ? seconds : -1;
  change(location, c);
}

void Library::setDuration(const std::string& location, double seconds) {
  Change c;
  c.duration = true;
  c.durationSeconds = seconds > 0 ? seconds : -1;
  change(location, c);
}

void Library::setSettings(const std::string& location, const VideoSettings& settings,
                          unsigned parts) {
  Change c;
  c.settingsParts = parts & VideoSettings::kAll;
  c.settingsValue = settings;
  if (c.settingsParts) change(location, c);
}

void Library::carryOverSettings(const std::string& location, const VideoSettings& settings,
                                int64_t record) {
  Change c;
  c.carryOver = true;
  c.carriedValue = settings;
  c.carriedRecord = record;
  change(location, c);
}

// Applies a change to the location's record; one for a file new to the
// library, or for the awaited link, waits for its fingerprint.
void Library::change(const std::string& location, const Change& c) {
  if (!available_ || location.empty()) return;
  if (const auto located = located_.find(location); located != located_.end()) {
    const auto same = byHash_.find(located->second);
    if (same == byHash_.end()) ++generation_;  // known() from now on
    apply(same != byHash_.end() ? same->second : addVideo(located->second, ""), c);
    return;
  }
  if (byAddress(location)) {
    const std::string key = keyOf(location);
    Fingerprinting* awaited = nullptr;
    if (openLink_ && openLink_->address == key) awaited = std::get_if<Fingerprinting>(&openLink_->by);
    if (awaited) {
      awaited->waiting.merge(c);
      if (!c.empty()) ++generation_;  // record() shows it already
      return;
    }
    // A link or a partial download by its address keeps its settings alone.
    const Change kept = keptAlone(location) ? addressPart(c) : c;
    if (keptAlone(location) && kept.empty()) return;
    const auto it = byStream_.find(key);
    apply(it != byStream_.end() ? it->second : addVideo("", key), kept);
    return;
  }
  const std::string path = normalPath(location);
  if (const auto it = files_.find(path); it != files_.end() && !unresolved_.count(path)) {
    apply(it->second.videoId, c);
    return;
  }
  resolve(path, c);
}

void Library::apply(int64_t id, const Change& c) {
  if (c.empty()) return;
  Video& v = videos_.at(id);
  overlay(v.record, c);
  const bool carry = c.carryOver && (!c.carriedRecord || c.carriedRecord == id);
  if (c.settingsParts || carry) {
    v.settings = c.settingsOver(v.hasSettings ? &v.settings : nullptr, id);
    v.hasSettings = true;
  }
  // Settings alone don't show in the browser; a format does in Stash's
  // VR and 2D lists.
  if (c.rating || c.plays || c.resume || c.duration || (c.settingsParts & VideoSettings::kFormat) ||
      (carry && c.carriedValue.hasFormat))
    ++generation_;
  writeVideo(id);
  if (ratingPlayObserver_ && !v.oshash.empty() && (c.rating || c.plays > 0))
    ratingPlayObserver_(v.oshash, c.rating, c.ratingValue, c.plays, c.playedAt);
}

int64_t Library::addVideo(const std::string& oshash, const std::string& streamKey) {
  const int64_t id = ++lastId_;
  Video& v = videos_[id];
  v.oshash = oshash;
  v.streamKey = streamKey;
  v.record.id = id;
  v.addedAt = now();
  (oshash.empty() ? byStream_[streamKey] : byHash_[oshash]) = id;
  writeVideo(id);
  return id;
}

void Library::indexFile(const std::string& path, const File& file) {
  files_[path] = file;
  bySize_.emplace(file.size, path);
}

void Library::unindexFile(const std::string& path) {
  const auto it = files_.find(path);
  if (it == files_.end()) return;
  const auto sameSize = bySize_.equal_range(it->second.size);
  for (auto s = sameSize.first; s != sameSize.second; ++s)
    if (s->second == path) {
      bySize_.erase(s);
      break;
    }
  files_.erase(it);
}

void Library::writeVideo(int64_t id) {
  const Video& v = videos_.at(id);
  Writer::Op op{Writer::Op::PutVideo,
                {id, v.oshash, v.streamKey, v.record, v.addedAt, v.hasSettings, v.settings},
                {}};
  writer_->push(std::move(op));
}

void Library::writeFile(const std::string& path) {
  Writer::Op op{Writer::Op::PutFile, {}, {path, files_.at(path)}};
  writer_->push(std::move(op));
}

void Library::writeDroppedFile(const std::string& path) {
  Writer::Op op{Writer::Op::DropFile, {}, {path, {}}};
  writer_->push(std::move(op));
}
