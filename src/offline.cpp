// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "offline.h"

#include "file_util.h"
#include "funscript.h"
#include "location.h"
#include "movietv_access.h"
#include "oshash.h"
#include "removable_drives.h"
#include "app_dirs.h"
#include "remote.h"
#include "server_json.h"
#include "stash_stream.h"
#include "thread_priority.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>

#include <fcntl.h>
#include <glib.h>
#include <linux/magic.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <utility>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

using Clock = std::chrono::steady_clock;
constexpr uint64_t kChunk = 1024 * 1024;
constexpr uint64_t kRewrite = 8 * kChunk;   // a continued .part's tail, written again
constexpr uint64_t kSyncEvery = 64 * kChunk;  // flushed and dropped from the page cache
constexpr uint64_t kSpare = 64 * kChunk;      // left free on a drive

int64_t unixNow() { return static_cast<int64_t>(std::time(nullptr)); }

std::string homeDir() {
  const char* home = std::getenv("HOME");
  return home ? home : "/";
}

std::string fileName(const std::string& location) {
  return location.substr(location.find_last_of('/') + 1);
}

std::string stem(const std::string& name) { return fs::path(name).stem().string(); }

// A small file's bytes; false if it can't be read.
bool readWhole(const std::string& location, std::string& bytes) {
  if (!remote::isRemote(location)) {
    std::ifstream in(location, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(in), {});
    return static_cast<bool>(in) || in.eof();
  }
  remote::Status status;
  auto file = remote::File::open(location, status);
  if (!file || file->size() > 64 * kChunk) return false;
  bytes.resize(file->size());
  for (uint64_t at = 0; at < bytes.size();) {
    const int64_t n = file->read(at, bytes.data() + at, bytes.size() - at);
    if (n <= 0) return false;
    at += n;
  }
  return true;
}

bool exists(const std::string& path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0;
}

bool plain(const fs::path& path, mode_t kind) {
  struct stat st;
  return ::lstat(path.c_str(), &st) == 0 && (st.st_mode & S_IFMT) == kind;
}

bool sameMovie(const Offline::Download& d, const MovieTvPlay& play) {
  return d.movie && d.movie->server == play.server && d.movie->item.id == play.item &&
         d.movie->version.id == play.version;
}

bool movieSource(const std::string& source) {
  return source.compare(0, 8, "movietv:") == 0 || isMovieTvItem(source);
}

bool hexString(const std::string& s, size_t size) {
  return s.size() == size && s.find_first_not_of("0123456789abcdef") == s.npos;
}

bool restore(const json& row, Offline::Download& d) {
  using namespace server_json;
  d.source = text(row, "source");
  d.root = row.contains("root") ? text(row, "root") : homeDir();
  d.path = text(row, "path");
  d.oshash = text(row, "oshash");
  const fs::path root(d.root);
  if (d.source.empty() || !validUtf8(d.source) || !validUtf8(d.root) || !root.is_absolute() ||
      root.lexically_normal() != root || (row.contains("path") && !row["path"].is_string())) return false;
  for (const char* key : {"size", "mtime", "done"})
    if (row.contains(key) && !row[key].is_number_integer()) return false;
  d.size = number<uint64_t>(row, "size");
  d.mtime = number<int64_t>(row, "mtime");
  const auto done = number<int64_t>(row, "done");
  if (done < 0 || d.size > INT64_MAX || (done && (d.path.empty() || !d.size || !hexString(d.oshash, 16))))
    return false;
  const auto underFolder = [&](const std::string& path) {
    const fs::path p(path);
    const auto name = p.filename();
    return validUtf8(path) && !name.empty() && name != "." && name != ".." && name != ".movietv" &&
           p.parent_path() == root / Offline::kFolder;
  };
  if (!d.path.empty() && !underFolder(d.path)) return false;
  if (row.contains("movie")) {
    d.movie = movie_download::load(row["movie"], done != 0);
    if (!d.movie || d.movie->source() != d.source || d.movie->version.parts.front().bytes != d.size)
      return false;
    const auto validator = text(row, "validator");
    if (!done && hexString(validator, 64)) d.validator = validator;
  } else if (movieSource(d.source)) {
    return false;
  }
  if (done) {
    d.state = Offline::Done{done, false};
    d.copied = d.size;
    const auto prefix = stem(fileName(d.path));
    for (const auto& s : array(row, "subtitles")) {
      if (!s.is_string()) continue;
      auto path = s.get<std::string>();
      if (underFolder(path) && path != d.path && fileName(path).compare(0, prefix.size(), prefix) == 0 &&
          (isSubtitleFile(path) || path == (fs::path(d.path).parent_path() / (prefix + ".funscript")).string()))
        d.subtitles.push_back(std::move(path));
    }
  }
  return true;
}

bool verified(const Offline::Download& d) {
  if (!plain(fs::path(d.path).parent_path(), S_IFDIR) || !plain(d.path, S_IFREG)) return false;
  const auto f = fingerprintFile(d.path);
  return f.size == d.size && !f.oshash.empty() && f.oshash == d.oshash;
}

// A card can be mounted in the same place as another. Missing art is
// optional, but never hand a link on a replacement card to a file reader.
bool safeAssets(const Offline::Download& d) {
  const auto& movie = *d.movie;
  if (movie.assets.empty()) return true;
  const auto base = fs::path(d.root) / Offline::kFolder / ".movietv";
  const auto dir = base / movie.assets;
  auto safe = [](const fs::path& path, mode_t type) {
    struct stat st;
    return ::lstat(path.c_str(), &st) == 0 ? (st.st_mode & S_IFMT) == type : errno == ENOENT;
  };
  if (!safe(base, S_IFDIR) || !safe(dir, S_IFDIR)) return false;
  if (!movie.poster.empty() && !safe(dir / movie.poster, S_IFREG)) return false;
  for (const auto& entry : movie.captions)
    if (!safe(dir / entry.second, S_IFREG)) return false;
  return true;
}

std::string digest(const std::string& text) {
  auto* hex = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text.c_str(), text.size());
  std::string result(hex);
  g_free(hex);
  return result;
}

uint64_t largestFile(const struct statfs& drive) {
  return drive.f_type == MSDOS_SUPER_MAGIC ? UINT32_MAX : UINT64_MAX;
}

// Never over a file that is there. A drive whose driver can't promise that
// (EINVAL) is looked at first.
bool renameNew(const std::string& from, const std::string& to) {
  if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return true;
  struct stat st;
  return errno == EINVAL && ::lstat(to.c_str(), &st) != 0 && errno == ENOENT &&
         ::rename(from.c_str(), to.c_str()) == 0;
}

// Not there at all, as remote::Status::Missing: a folder off limits or a
// drive's error isn't.
bool missing(const std::string& path) {
  struct stat st;
  return ::stat(path.c_str(), &st) != 0 && (errno == ENOENT || errno == ENOTDIR);
}

// Whether a server (its root locator) answers on its port within two seconds.
bool answers(const std::string& server) {
  addrinfo hints{}, *found = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(remote::host(server).c_str(), std::to_string(remote::port(server)).c_str(), &hints,
                  &found) != 0)
    return false;
  bool ok = false;
  for (addrinfo* a = found; a && !ok; a = a->ai_next) {
    const int fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
    if (fd < 0) continue;
    if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
      ok = true;
    } else if (errno == EINPROGRESS) {
      pollfd p{fd, POLLOUT, 0};
      int error = 0;
      socklen_t length = sizeof(error);
      ok = poll(&p, 1, 2000) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 &&
           error == 0;
    }
    ::close(fd);
  }
  freeaddrinfo(found);
  return ok;
}

}  // namespace

struct Offline::Shared {
  std::mutex mutex;
  std::condition_variable wake, watchWake;
  bool quit = false, playing = false, pausedAll = false, rescan = false;
  bool watchStash = false, stashDown = false;
  std::atomic<bool> scripts{false};  // funscripts are copied with their videos
  std::vector<Download> items;
  std::set<int64_t> hidden;  // hide()
  int64_t nextId = 1;
  std::vector<Drive> drives;
  std::set<std::string> hosts, down;  // the servers to ask, and those that don't answer (roots)
  std::vector<Download> finished;
  std::vector<std::string> deleting;  // partial files to release
  std::vector<Download> removed;  // completed files and private assets to release
  std::map<std::string, MovieSource> accounts;
  using Title = std::pair<std::string, std::string>;
  std::map<Title, MovieTvProgress> progress;
  uint64_t nextRevision = 1;
  // Worker only: don't read the ends of every file on every space check.
  using Stamp = std::tuple<dev_t, ino_t, time_t, long>;
  std::map<std::string, Stamp> checkedFiles;
  uint64_t version = 1;
  bool dirty = false;      // offline.json is to be written
  // The download being copied, whether it has been cancelled, and its
  // source's reader while one is open (to stop a read under way).
  struct Current {
    int64_t id = 0;
    bool cancelled = false;
    remote::Reader* reader = nullptr;
    StashReader* stashReader = nullptr;
    std::atomic<bool> interrupted{false};
    std::shared_ptr<MovieTvAccess> access;
    std::optional<MovieTvOriginal> original;
    MovieTvFingerprint fingerprint;
  };
  std::optional<Current> current;
  std::thread worker, watcher;

  std::shared_ptr<MovieTvAccess> movieAccess(const std::string& id, Wait* waiting = nullptr) const {
    const auto it = accounts.find(id);
    if (it == accounts.end()) return {};
    if (auto* paused = std::get_if<Waiting>(&it->second)) {
      if (waiting) *waiting = paused->why;
      return {};
    }
    auto access = std::get<std::weak_ptr<MovieTvAccess>>(it->second).lock();
    if (access && access->available()) return access;
    if (waiting && access && access->refused) *waiting = Wait::SignIn;
    return {};
  }

  Download* item(int64_t id) {
    for (Download& d : items)
      if (d.id == id) return &d;
    return nullptr;
  }
  bool hasCopy(const Title& title) const {
    // A missing drive still owns a copy. A queued replacement does not.
    return std::any_of(items.begin(), items.end(), [&](const Download& d) {
      return d.done() && d.movie && d.movie->server == title.first && d.movie->item.id == title.second;
    });
  }
  void changed() {
    ++version;
    dirty = true;
  }
  void cancelRead() {
    if (!current) return;
    current->interrupted = true;
    if (current->reader) current->reader->cancel();
    if (current->stashReader) current->stashReader->cancel();
  }
  void cancelCurrent() {
    current->cancelled = true;
    cancelRead();
  }
  // Changes download `id`, if it is still listed.
  template <class Change>
  bool update(int64_t id, Change change) {
    std::lock_guard lock(mutex);
    Download* found = item(id);
    if (!found) return false;
    change(*found);
    ++version;
    return true;
  }
  void wait(int64_t id, Wait why) {
    update(id, [&](Download& item) { item.state = Waiting{why}; });
  }
  void fail(int64_t id, Failure why) {
    update(id, [&](Download& item) { item.state = Failed{why}; });
  }

  // A copy's source, opened: a remote file, Stash's stream, or a local file.
  struct SourceReader {
    std::unique_ptr<remote::Reader> remote;
    std::unique_ptr<StashReader> streamed;
    int in = -1;
  };
  // How a copy's reading ended.
  enum class Outcome { Copying, Stopped, Cancelled };
  struct Copied {
    Outcome outcome = Outcome::Copying;
    std::optional<Wait> failed;  // whose fault it was
    bool sourceChanged = false;
    bool denied = false;
  };

  void work();
  void watch();
  void scan();
  void save();
  void copy(Download& d);
  std::optional<FileFingerprint> checkSource(Download& d);
  std::optional<FileFingerprint> checkMovie(Download& d);
  void movieError(int64_t id, MovieTvError::Reason reason);
  void enqueue(Download d);
  bool reuse(const Download& d, const FileFingerprint& source);
  void publish(const Download& d, Download result, int64_t reused);
  bool erase(int64_t id);
  void chooseName(Download& d, const fs::path& folder);
  int openPart(const Download& d, const FileFingerprint& source, bool same, uint64_t& offset);
  SourceReader openSource(const Download& d, const FileFingerprint& source, uint64_t offset);
  Copied copyBytes(const Download& d, uint64_t size, SourceReader& in, int out, uint64_t& offset);
  void leave(const Download& d, const Copied& copied, uint64_t offset);
  void finish(const Download& d, const FileFingerprint& source);
  std::vector<std::string> copySubtitles(const Download& d, const fs::path& folder);
  bool removeQueued();
  void settle();
};

// offline.json: queue, associations and title checkpoints. A transfer's
// byte offset comes from its .part file.
void Offline::Shared::save() {
  std::vector<Download> rows;
  std::map<Title, MovieTvProgress> bookmarks;
  bool paused;
  {
    std::lock_guard lock(mutex);
    // Not while files of downloads no longer listed are still to be deleted: a kill then leaves a
    // cancelled download listed, not its files with nothing naming them. A deletion that fails
    // is not tried again.
    if (!dirty || !deleting.empty() || !removed.empty() || (current && current->cancelled)) return;
    dirty = false;
    paused = pausedAll;
    rows = items;
    bookmarks = progress;
  }
  json list = json::array(), states = json::array();
  for (const Download& d : rows) {
    const Done* done = std::get_if<Done>(&d.state);
    json row{{"source", d.source}, {"root", d.root}, {"path", d.path},
             {"oshash", d.oshash}, {"size", d.size}, {"mtime", d.mtime},
             {"done", done ? done->at : int64_t(0)}, {"subtitles", d.subtitles}};
    if (d.movie) {
      row["movie"] = movie_download::save(*d.movie);
      if (!d.validator.empty()) row["validator"] = d.validator;
    }
    list.push_back(std::move(row));
  }
  for (const auto& [key, state] : bookmarks) {
    auto row = movie_download::save(state);
    row["server"] = key.first;
    row["item"] = key.second;
    states.push_back(std::move(row));
  }
  const fs::path dir = dataDir();
  std::error_code ec;
  fs::create_directories(dir, ec);
  // Its strings are UTF-8: add() checks a source and its drive, and paths and subtitles are
  // made of those and of names checked in copy() or parsed from JSON (Stash's, or this file
  // read back). replace is the last guard, as an exception here would end the app.
  const json all{{"paused", paused}, {"downloads", std::move(list)}, {"movieProgress", std::move(states)}};
  if (!replaceFile(dir / "offline.json", all.dump(1, ' ', false, json::error_handler_t::replace) + '\n', true)) {
    std::lock_guard lock(mutex);
    dirty = true;
    std::fprintf(stderr, "Offline: could not save downloads\n");
  }
}

// Deletes the files in `deleting`; whether there were any.
bool Offline::Shared::removeQueued() {
  std::vector<std::string> doomed;
  std::vector<Download> releases;
  {
    std::lock_guard lock(mutex);
    doomed.swap(deleting);
    releases.swap(removed);
  }
  if (doomed.empty() && releases.empty()) return false;
  std::set<fs::path> mounted{homeDir()};
  for (const auto& drive : mountedDrives()) mounted.insert(drive.mountPoint);
  std::error_code ec;
  for (const fs::path path : doomed) {
    const auto folder = path.parent_path();
    if (mounted.count(folder.parent_path()) && plain(folder, S_IFDIR) && plain(path, S_IFREG)) ::unlink(path.c_str());
  }
  for (const Download& d : releases) {
    if (!mounted.count(d.root)) continue;
    if (d.movie) movie_download::removeAssets(*d.movie, d.root);
    // A different card can be mounted at the same path by now.
    if (d.path.empty() || !verified(d)) continue;
    if (!fs::remove(d.path, ec)) continue;
    for (const auto& sub : d.subtitles)
      if (plain(sub, S_IFREG)) ::unlink(sub.c_str());
  }
  return true;
}

// Deletes the files waiting for it, then saves the list: in this order, as save() waits for them.
void Offline::Shared::settle() {
  if (removeQueued()) scan();
  save();
}

// The drives, their space, and which copies are there.
void Offline::Shared::scan() {
  std::vector<Drive> found;
  Drive home;
  home.root = homeDir();
  home.internal = true;
  found.push_back(home);
  for (const RemovableDrives::Drive& r : mountedDrives()) {
    Drive d;
    d.root = r.mountPoint;
    d.label = r.label;
    d.card = r.kind == RemovableDrives::Kind::Card;
    found.push_back(d);
  }
  for (Drive& d : found) {
    struct statfs st;
    if (::statfs(d.root.c_str(), &st) != 0) continue;
    d.total = static_cast<uint64_t>(st.f_blocks) * st.f_frsize;
    d.free = static_cast<uint64_t>(st.f_bavail) * st.f_frsize;
    d.largestFile = largestFile(st);
  }
  std::vector<Download> done;
  {
    std::lock_guard lock(mutex);
    for (const Download& d : items)
      if (d.done()) done.push_back(d);
  }
  std::map<int64_t, bool> there;
  std::map<std::string, Stamp> checked;
  for (const auto& d : done) {
    if (!d.movie) {
      there[d.id] = exists(d.path);
      continue;
    }
    // Check the ends on first sight and after a drive change, never on
    // the frame thread. A missing card is not a missing server title.
    const auto mounted = std::any_of(found.begin(), found.end(), [&](const Drive& x) { return x.root == d.root; });
    struct stat st;
    bool present = mounted && plain(fs::path(d.path).parent_path(), S_IFDIR) &&
                   ::lstat(d.path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && uint64_t(st.st_size) == d.size;
    if (present) {
      const Stamp stamp{st.st_dev, st.st_ino, st.st_ctim.tv_sec, st.st_ctim.tv_nsec};
      const auto previous = checkedFiles.find(d.path);
      if (!checked.count(d.path) && (previous == checkedFiles.end() || previous->second != stamp))
        present = verified(d);
      if (present) checked.emplace(d.path, stamp);
      present = present && safeAssets(d);
    }
    there[d.id] = present;
  }
  checkedFiles.swap(checked);
  std::lock_guard lock(mutex);
  if (rescan) return;
  bool changes = found.size() != drives.size();
  for (Download& d : items) {
    const auto it = there.find(d.id);
    Done* done = std::get_if<Done>(&d.state);
    if (it == there.end() || !done || it->second == done->present) continue;
    done->present = it->second;
    changes = true;
  }
  std::set<std::string> counted;
  for (Drive& drive : found)
    for (const Download& d : items)
      if (d.root == drive.root && d.present() && counted.insert(d.path).second) drive.used += d.size;
  for (size_t i = 0; i < found.size() && !changes; ++i)
    changes = found[i].root != drives[i].root || found[i].used != drives[i].used ||
              found[i].free / kChunk != drives[i].free / kChunk;
  drives = std::move(found);
  if (changes) ++version;
}

void Offline::Shared::work() {
  runInBackground(Background::Cpu);
  std::map<int64_t, Clock::time_point> retryAt;
  auto scanned = Clock::time_point{};
  for (;;) {
    bool stop, rescanNow;
    uint64_t revision, before;
    {
      std::lock_guard lock(mutex);
      stop = quit;
      rescanNow = std::exchange(rescan, false);
      revision = nextRevision;
      before = version;
    }
    // Also when closing: offline.json no longer lists these, so nothing would remove them later.
    if (removeQueued()) rescanNow = true;
    if (stop) break;
    if (rescanNow || Clock::now() - scanned > std::chrono::seconds(5)) {
      scan();
      scanned = Clock::now();
    }
    save();
    Download next;
    {
      std::unique_lock lock(mutex);
      // A wake during a scan or save has no waiter. Don't start a new
      // transfer after shutdown or sleep over a removal or checkpoint.
      if (quit || rescan || !removed.empty() || !deleting.empty() ||
          (dirty && (revision != nextRevision || before != version))) continue;
      const Download* pick = nullptr;
      std::shared_ptr<MovieTvAccess> access;
      if (!pausedAll && !playing)
        for (const Download& d : items) {
          if (d.done() || d.is<Failed>()) continue;
          const Waiting* waiting = std::get_if<Waiting>(&d.state);
          const auto at = retryAt.find(d.id);
          if (waiting && at != retryAt.end() && at->second > Clock::now()) continue;
          if (d.movie) {
            Wait why = Wait::Server;
            access = movieAccess(d.movie->server, &why);
            if (!access) {
              if (!waiting || waiting->why != why) {
                item(d.id)->state = Waiting{why};
                ++version;
              }
              continue;
            }
          }
          const bool unreachable = remote::isRemote(d.source) ? down.count(remote::root(d.source)) > 0
                                                             : isStashSource(d.source) && stashDown;
          if (unreachable) {
            if (!waiting || waiting->why != Wait::Server) {
              item(d.id)->state = Waiting{Wait::Server};
              ++version;
            }
            continue;
          }
          pick = &d;
          break;
        }
      if (!pick) {
        wake.wait_for(lock, std::chrono::seconds(5));
        continue;
      }
      next = *pick;
      current.emplace();
      current->id = next.id;
      if (next.movie) current->access = std::move(access);
    }
    copy(next);
    std::lock_guard lock(mutex);
    // Cancelled while it was copied, at whatever step: its .part is of no use.
    if (current->cancelled && !next.path.empty()) deleting.push_back(next.path + ".part");
    if (next.movie && current->interrupted && !quit) {
      if (auto* d = item(next.id); d && !d->done()) {
        Wait why = Wait::Server;
        if (movieAccess(next.movie->server, &why)) d->state = Held{};
        else d->state = Waiting{why};
        ++version;
      }
    }
    current.reset();
    for (auto at = retryAt.begin(); at != retryAt.end();)
      at = at->second <= Clock::now() ? retryAt.erase(at) : std::next(at);
    if (const Download* d = item(next.id); d && d->is<Waiting>())
      retryAt[next.id] = Clock::now() + std::chrono::seconds(10);
  }
}

// Copies one download as far as it gets: done, held (a video plays, Pause
// all), cancelled, or waiting for its server or drive. d.path is left as the
// copy's path once it has one.
void Offline::Shared::copy(Download& d) {
  const std::optional<FileFingerprint> source = checkSource(d);
  if (!source || current->interrupted || reuse(d, *source)) return;
  {
    std::lock_guard lock(mutex);
    if (std::none_of(drives.begin(), drives.end(), [&](const Drive& x) { return x.root == d.root; })) {
      if (auto* found = item(d.id)) found->state = Waiting{Wait::Drive};
      ++version;
      return;
    }
  }
  const fs::path folder = fs::path(d.root) / kFolder;
  std::error_code ec;
  fs::create_directory(folder, ec);
  if (ec || !plain(folder, S_IFDIR)) return wait(d.id, Wait::Drive);
  bool same = d.size == source->size && d.mtime == source->mtime && !d.path.empty() && !exists(d.path);
  if (d.movie) {
    const auto validator = digest(current->fingerprint.ifRange);
    same = same && d.validator == validator && d.oshash == source->oshash;
    d.validator = validator;
  }
  if (d.path.empty() || exists(d.path)) chooseName(d, folder);
  uint64_t offset = 0;
  const int out = openPart(d, *source, same, offset);
  if (out < 0) return;
  SourceReader in = openSource(d, *source, offset);
  const Copied copied = copyBytes(d, source->size, in, out, offset);
  const bool synced = ::fdatasync(out) == 0;
  ::close(out);
  if (!synced) return wait(d.id, Wait::Drive);
  if (copied.outcome != Outcome::Copying || copied.failed) {
    leave(d, copied, offset);
    return;
  }
  finish(d, *source);
}

void Offline::Shared::movieError(int64_t id, MovieTvError::Reason reason) {
  using Reason = MovieTvError::Reason;
  if (current->interrupted) return;
  if (current->access->refused || reason == Reason::Refused) return wait(id, Wait::SignIn);
  if (reason == Reason::AccessDenied || reason == Reason::PlaybackDenied) return fail(id, Failure::Denied);
  if (reason == Reason::NoDirectPlay || reason == Reason::OriginalRequired)
    return fail(id, Failure::Incompatible);
  if (reason == Reason::NoVersions || reason == Reason::MultipleParts) return fail(id, Failure::Gone);
  if (reason == Reason::TrackUnavailable) return fail(id, Failure::TrackUnavailable);
  if (reason == Reason::SaveFailed) return wait(id, Wait::Drive);
  wait(id, Wait::Server);
}

// Permission and the original's two ranges are required even when a
// local file would let us skip the transfer.
std::optional<FileFingerprint> Offline::Shared::checkMovie(Download& d) {
  auto& job = *current;
  auto play = d.movie->play();
  auto reply = job.access->original(play, job.interrupted);
  if (auto* e = std::get_if<MovieTvError>(&reply)) {
    movieError(d.id, e->reason);
    return {};
  }
  job.original = std::get<MovieTvOriginal>(std::move(reply));
  const auto& file = job.original->file;
  auto movie = movie_download::describe(play, job.access->service(), job.original->title);
  if (!movie || movie->source() != d.source || movie->service != d.movie->service ||
      movie->version.parts.front().id != d.movie->version.parts.front().id ||
      file.serverId != play.server || file.item != play.item || file.version != play.version ||
      file.fileName != movie->version.parts.front().name) {
    fail(d.id, Failure::Gone);
    return {};
  }
  if (job.interrupted) return {};
  auto answer = movieTvFingerprint(file, job.interrupted);
  if (auto* e = std::get_if<MovieTvError>(&answer)) {
    if (e->reason == MovieTvError::Reason::PlaybackDenied) job.access->denyDownload(movie->item.section);
    movieError(d.id, e->reason);
    return {};
  }
  job.fingerprint = std::get<MovieTvFingerprint>(std::move(answer));
  if (job.fingerprint.ifRange.empty() || job.fingerprint.print.oshash.empty() ||
      job.fingerprint.print.size != movie->version.parts.front().bytes) {
    wait(d.id, Wait::Broken);
    return {};
  }
  d.movie = std::move(movie);
  return job.fingerprint.print;
}

std::optional<FileFingerprint> Offline::Shared::checkSource(Download& d) {
  if (d.movie) return checkMovie(d);
  const bool stash = isStashSource(d.source);
  const bool local = !stash && !remote::isRemote(d.source);
  bool gone = false;
  const FileFingerprint source = stash ? stashFingerprint(d.source, gone) : fingerprintFile(d.source);
  if (source.oshash.empty()) {
    if (remote::isRemote(d.source)) {
      remote::Entry entry;
      gone = remote::stat(d.source, entry) == remote::Status::Missing;
    } else if (!stash) {
      gone = missing(d.source);
    }
    gone ? fail(d.id, Failure::Gone) : wait(d.id, local ? Wait::Unreadable : Wait::Server);
    return std::nullopt;
  }
  return source;
}

bool Offline::Shared::reuse(const Download& d, const FileFingerprint& source) {
  std::vector<Download> candidates;
  {
    std::lock_guard lock(mutex);
    for (const auto& other : items)
      if (other.present() && other.oshash == source.oshash && other.size == source.size)
        candidates.push_back(other);
  }
  for (const auto& other : candidates) {
    if (!verified(other)) continue;
    Download result = d;
    result.path = other.path;
    result.root = other.root;
    result.oshash = source.oshash;
    result.size = source.size;
    result.mtime = source.mtime;
    result.subtitles = other.subtitles;
    publish(d, std::move(result), other.id);
    return true;
  }
  return false;
}

// Its name: the source's, or "Name (2).ext" when that is taken.
void Offline::Shared::chooseName(Download& d, const fs::path& folder) {
  const auto name = d.movie ? d.movie->version.parts.front().name : fileName(d.source);
  auto ext = fs::path(name).extension().string();
  if (ext.size() > 32) ext.clear();
  auto base = name.substr(0, name.size() - ext.size());
  for (int n = 1;; ++n) {
    const auto suffix = (n == 1 ? "" : " (" + std::to_string(n) + ")") + ext;
    // Leave room for ".part", cutting only between UTF-8 characters.
    if (base.size() + suffix.size() > 250) {
      base.resize(250 - suffix.size());
      while (!base.empty() && !validUtf8(base)) base.pop_back();
    }
    const std::string path = (folder / (base + suffix)).string();
    // A path still to be deleted is taken as well: its deletion would hit this copy's file.
    // Without regard to case, as an exFAT, FAT or NTFS drive holds names.
    const std::string folded = foldFileName(path);
    auto other = [&](const Download& x) {
      if (x.id == d.id || x.path.empty()) return false;
      const auto taken = foldFileName(x.path);
      return taken == folded || taken == folded + ".part" || taken + ".part" == folded;
    };
    auto doomed = [&](const std::string& x) {
      const std::string queued = foldFileName(x);
      return queued == folded || queued == folded + ".part";
    };
    struct stat st;
    if (!::lstat(path.c_str(), &st) || !::lstat((path + ".part").c_str(), &st)) continue;
    std::lock_guard lock(mutex);
    const bool taken = std::any_of(items.begin(), items.end(), other) ||
                       std::any_of(removed.begin(), removed.end(), other) ||
                       std::any_of(deleting.begin(), deleting.end(), doomed);
    if (!taken) {
      d.path = path;
      return;
    }
  }
}

// The .part file, opened where its copy goes on from (`offset`), and the
// download marked as copying. -1 if it can't be: no room, no drive, or the
// download is gone.
int Offline::Shared::openPart(const Download& d, const FileFingerprint& source, bool same, uint64_t& offset) {
  const std::string part = d.path + ".part";
  const int out = ::open(part.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
  struct stat st;
  if (out < 0 || ::fstat(out, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
    if (out >= 0) ::close(out);
    wait(d.id, Wait::Drive);
    return -1;
  }
  const uint64_t length = st.st_size;
  offset = same && length <= source.size && length > kRewrite ? length - kRewrite : 0;
  // A changed original can replace a large partial even on a nearly
  // full drive. Count the space released by truncating it.
  struct statfs room;
  if (::ftruncate(out, static_cast<off_t>(offset)) || ::fstatfs(out, &room)) {
    ::close(out);
    wait(d.id, Wait::Drive);
    return -1;
  }
  if (!update(d.id, [&](Download& item) {
        const bool persist = d.movie || item.path != d.path || item.size != source.size ||
                             item.mtime != source.mtime || item.oshash != source.oshash;
        item.movie = d.movie;
        item.validator = d.validator;
        item.path = d.path;
        item.size = source.size;
        item.mtime = source.mtime;
        item.oshash = source.oshash;
        item.copied = offset;
        item.state = Copying{};
        if (persist) dirty = true;
      })) {
    ::close(out);
    return -1;
  }
  settle();
  const uint64_t free = static_cast<uint64_t>(room.f_bavail) * room.f_frsize;
  const bool tooLarge = source.size > largestFile(room);
  if (tooLarge || free < source.size - offset + kSpare) {
    ::close(out);
    fail(d.id, tooLarge ? Failure::TooLarge : Failure::NoRoom);
    return -1;
  }
  std::printf("Offline: %s a download\n", offset ? "continuing" : "starting");
  return out;
}

// The source from `offset` on. A remote or Stash reader is kept where a
// cancel, Pause all or a video can stop its read, and dropped if one of them
// came while it opened.
Offline::Shared::SourceReader Offline::Shared::openSource(const Download& d,
                                                          const FileFingerprint& source,
                                                          uint64_t offset) {
  SourceReader in;
  if (remote::isRemote(d.source)) {
    remote::Status status;
    in.remote = remote::Reader::open(d.source, offset, status);
    std::lock_guard lock(mutex);
    if (quit || current->cancelled || pausedAll || playing) in.remote.reset();
    else current->reader = in.remote.get();
  } else if (d.movie || isStashSource(d.source)) {
    in.streamed = d.movie ? StashReader::open(current->original->file, offset, current->fingerprint)
                          : StashReader::open(d.source, offset, source);
    std::lock_guard lock(mutex);
    if (current->interrupted) in.streamed.reset();
    else current->stashReader = in.streamed.get();
  } else {
    in.in = ::open(d.source.c_str(), O_RDONLY | O_CLOEXEC);
  }
  return in;
}

// Copies from `offset` to `size` while nothing stops it, then closes the
// source; `offset` is left where it got.
Offline::Shared::Copied Offline::Shared::copyBytes(const Download& d, uint64_t size, SourceReader& in,
                                                   int out, uint64_t& offset) {
  const bool local = !d.movie && !isStashSource(d.source) && !remote::isRemote(d.source);
  const Wait unread = local ? Wait::Unreadable : Wait::Server;
  std::vector<char> buffer(kChunk);
  Copied copied;
  if (!in.remote && !in.streamed && in.in < 0) copied.failed = unread;
  uint64_t synced = offset;
  auto windowStart = Clock::now();
  uint64_t windowBytes = 0;
  double speed = 0;
  auto lastShown = Clock::now();
  while (!copied.failed && offset < size) {
    {
      std::lock_guard lock(mutex);
      if (current->cancelled || quit) copied.outcome = Outcome::Cancelled;
      else if (current->interrupted) copied.outcome = Outcome::Stopped;
    }
    if (copied.outcome != Outcome::Copying) break;
    const uint64_t want = std::min<uint64_t>(kChunk, size - offset);
    const int64_t n = in.remote     ? in.remote->read(buffer.data(), want)
                      : in.streamed ? in.streamed->read(buffer.data(), want)
                                    : ::pread(in.in, buffer.data(), want, static_cast<off_t>(offset));
    if (n <= 0) {
      copied.failed = unread;
      break;
    }
    for (int64_t at = 0; at < n;) {
      const ssize_t w = ::pwrite(out, buffer.data() + at, n - at, static_cast<off_t>(offset + at));
      if (w <= 0) {
        copied.failed = Wait::Drive;
        break;
      }
      at += w;
    }
    if (copied.failed) break;
    offset += n;
    windowBytes += n;
    if (offset - synced >= kSyncEvery) {
      ::fdatasync(out);
      ::posix_fadvise(out, 0, 0, POSIX_FADV_DONTNEED);
      synced = offset;
    }
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - windowStart).count();
    if (seconds >= 2) {
      speed = windowBytes / seconds;
      windowStart = now;
      windowBytes = 0;
    }
    if (now - lastShown >= std::chrono::milliseconds(500)) {
      lastShown = now;
      update(d.id, [&](Download& item) {
        item.copied = offset;
        item.speed = speed;
      });
      // Changes made meanwhile take effect now, not after this copy: the files of downloads
      // removed or cancelled are deleted, and the list is saved (if it changed).
      settle();
    }
  }
  {
    std::lock_guard lock(mutex);
    current->reader = nullptr;
    current->stashReader = nullptr;
    // A read cancelled to stop it.
    if (copied.failed && (current->cancelled || quit)) copied.outcome = Outcome::Cancelled;
    else if (copied.failed && current->interrupted) copied.outcome = Outcome::Stopped;
  }
  copied.sourceChanged = in.streamed && in.streamed->changed();
  copied.denied = d.movie && in.streamed && in.streamed->denied();
  in.remote.reset();
  in.streamed.reset();
  if (in.in >= 0) ::close(in.in);
  return copied;
}

// A copy that stopped before its end: held, queued again, or waiting.
void Offline::Shared::leave(const Download& d, const Copied& copied, uint64_t offset) {
  if (copied.outcome == Outcome::Cancelled) return;
  if (copied.outcome == Outcome::Stopped) {
    update(d.id, [&](Download& item) {
      item.copied = offset;
      item.state = Held{};
    });
    return;
  }
  if (d.movie && current->access->refused) return wait(d.id, Wait::SignIn);
  if (copied.denied) {
    current->access->denyDownload(d.movie->item.section);
    return fail(d.id, Failure::Denied);
  }
  if (d.movie && copied.sourceChanged) {
    ::unlink((d.path + ".part").c_str());
    update(d.id, [&](Download& item) {
      item.state = Waiting{Wait::Broken};
      item.validator.clear();
      item.copied = 0;
      dirty = true;
    });
    return;
  }
  if (copied.sourceChanged) {
    std::printf("Offline: a download's source changed; starting it again\n");
    update(d.id, [&](Download& item) { item.state = Queued{}; });
    return;
  }
  wait(d.id, exists(d.root) ? *copied.failed : Wait::Drive);
}

// A copy read to its end: checked, given its name, its subtitles beside it, and done.
void Offline::Shared::finish(const Download& d, const FileFingerprint& source) {
  const std::string part = d.path + ".part";
  std::error_code ec;
  // Checked as Stash would know it before it is the copy.
  const FileFingerprint copied = fingerprintFile(part);
  if (copied.size != source.size || copied.oshash != source.oshash) {
    std::fprintf(stderr, "Offline: a copy didn't match its source; starting it again\n");
    fs::remove(part, ec);
    update(d.id, [&](Download& item) {
      item.state = Waiting{Wait::Broken};
      item.mtime = 0;  // from the start next time
      item.copied = 0;
    });
    return;
  }
  Download result = d;
  result.size = source.size;
  result.oshash = source.oshash;
  result.mtime = source.mtime;
  publish(d, std::move(result), 0);
}

// Publish a new association only after its own assets are ready, including
// when a different association supplied the verified video bytes.
void Offline::Shared::publish(const Download& d, Download result, int64_t reused) {
  if (result.movie) {
    auto movie = std::make_shared<MovieTvCopy>(*result.movie);
    const auto error = movie_download::storeAssets(*movie, result.root, *current->original,
                                                    current->access->view(), current->interrupted);
    if (error || current->interrupted || !current->access->available()) {
      movie_download::removeAssets(*movie, result.root);
      movieError(d.id, error ? error->reason : MovieTvError::Reason::Unreachable);
      return;
    }
    result.movie = std::move(movie);
  }
  const std::string part = d.path + ".part";
  if (!reused && !renameNew(part, d.path)) {
    if (result.movie) movie_download::removeAssets(*result.movie, result.root);
    return wait(d.id, Wait::Drive);
  }
  std::vector<std::string> added;
  if (!result.movie) {
    added = copySubtitles(result, fs::path(result.path).parent_path());
    result.subtitles.insert(result.subtitles.end(), added.begin(), added.end());
  }
  struct stat st {};
  const bool present = !::lstat(result.path.c_str(), &st) && S_ISREG(st.st_mode) &&
                       uint64_t(st.st_size) == result.size;
  std::unique_lock lock(mutex);
  auto* dest = item(d.id);
  const auto* from = reused ? item(reused) : nullptr;
  if (!dest || !present || (result.movie && (current->interrupted || !current->access->available())) ||
      (reused && (!from || !from->present() || from->path != result.path ||
                  from->oshash != result.oshash || from->size != result.size))) {
    if (dest) dest->state = Held{};
    lock.unlock();
    if (result.movie) movie_download::removeAssets(*result.movie, result.root);
    for (const auto& sub : added) ::unlink(sub.c_str());
    if (!reused && present) renameNew(d.path, part);
    return;
  }
  if (reused && !d.path.empty()) deleting.push_back(part);
  result.state = Done{unixNow(), true};
  result.copied = result.size;
  result.validator.clear();
  if (result.movie) {
    const auto& m = *result.movie;
    progress.try_emplace({m.server, m.item.id},
                         MovieTvProgress{nextRevision++, movieTvBookmark(m.item), {}, current->original->siblings});
  } else {
    if (reused && !added.empty())
      for (auto& row : items)
        if (row.path == result.path) row.subtitles = result.subtitles;
    finished.push_back(result);
    finished.back().mtime = st.st_mtime;  // the copy's, for the library
  }
  *dest = std::move(result);
  // Done ones after those to go.
  std::stable_partition(items.begin(), items.end(),
                        [](const Download& x) { return !x.done(); });
  changed();
  rescan = true;
  std::printf("Offline: a download finished\n");
}

// Subtitles beside it with its name, under the copy's; Stash's captions as
// WebVTT, as it serves them. The files written.
std::vector<std::string> Offline::Shared::copySubtitles(const Download& d, const fs::path& folder) {
  const bool stash = isStashSource(d.source);
  std::vector<std::string> subtitles, beside;
  if (remote::isRemote(d.source)) beside = remote::subtitlesBeside(d.source);
  else if (!stash) beside = localSubtitles(d.source);
  const std::string sourceStem = composeAccents(stem(fileName(d.source))), copyStem = stem(fileName(d.path));
  auto keep = [&](const std::string& name, const std::string& bytes) {
    const std::string target = (folder / name).string();
    if (fs::path(name).filename() != name || !validUtf8(name)) return;
    const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return;
    const auto written = ::write(fd, bytes.data(), bytes.size());
    if (!::close(fd) && written == static_cast<ssize_t>(bytes.size())) subtitles.push_back(target);
    else ::unlink(target.c_str());
  };
  for (const std::string& sub : beside) {
    const std::string name = composeAccents(fileName(sub)),
                      kept = copyStem + name.substr(std::min(sourceStem.size(), name.size()));
    if (!validUtf8(kept)) {  // offline.json holds UTF-8 only
      std::printf("Offline: a subtitle's name isn't UTF-8; not downloaded\n");
      continue;
    }
    std::string bytes;
    if (readWhole(sub, bytes)) keep(kept, bytes);
  }
  if (stash)
    for (const StashCaption& c : stashCaptions(d.source))
      keep(copyStem + (c.language.empty() ? "" : "." + c.language) + "." + c.format, c.text);
  // Its funscript, kept (and removed) as a subtitle is.
  if (scripts && validUtf8(copyStem))
    if (const std::string script = stash ? stashFunscript(d.source) : readFunscript(d.source);
        !script.empty())
      keep(copyStem + ".funscript", script);
  return subtitles;
}

void Offline::Shared::watch() {
  std::map<std::string, Clock::time_point> askAt;
  auto stashAt = Clock::time_point{};
  std::unique_lock lock(mutex);
  while (!quit) {
    const std::set<std::string> hosts = this->hosts;
    std::set<std::string> nowDown = down;
    const bool askStash = watchStash || std::any_of(items.begin(), items.end(), [](const Download& d) {
                            return !d.done() && isStashSource(d.source);
                          });
    bool stashNowDown = stashDown;
    lock.unlock();
    bool back = false;
    for (const std::string& server : hosts) {
      auto& at = askAt[server];
      if (Clock::now() < at) continue;
      const bool up = answers(server);
      at = Clock::now() + std::chrono::seconds(up ? 20 : 4);
      if (up && nowDown.erase(server)) back = true;
      if (!up) nowDown.insert(server);
    }
    // Stash by an HTTP request (its proxy, redirects and certificate as
    // for anything else asked of it), less often.
    if (!askStash) {
      stashNowDown = false;
      stashAt = {};
    } else if (Clock::now() >= stashAt) {
      const bool up = stashAnswers();
      stashAt = Clock::now() + std::chrono::seconds(up ? 30 : 5);
      if (up && stashNowDown) back = true;
      stashNowDown = !up;
    }
    lock.lock();
    for (auto it = nowDown.begin(); it != nowDown.end();)
      it = this->hosts.count(*it) ? std::next(it) : nowDown.erase(it);
    if (nowDown != down || stashNowDown != stashDown) {
      down = nowDown;
      stashDown = stashNowDown;
      ++version;
      if (back) wake.notify_all();
    }
    watchWake.wait_for(lock, std::chrono::seconds(1));
  }
}

Offline::Offline() : shared_(std::make_shared<Shared>()) {}

Offline::~Offline() {
  {
    std::lock_guard lock(shared_->mutex);
    shared_->quit = true;
    shared_->cancelRead();
  }
  shared_->wake.notify_all();
  shared_->watchWake.notify_all();
  if (shared_->worker.joinable()) shared_->worker.join();
  // An answer can take seconds to come; it finds nothing to tell.
  if (shared_->watcher.joinable()) shared_->watcher.detach();
  shared_->save();
}

void Offline::start() {
  Shared& sh = *shared_;
  std::ifstream in(dataDir() / "offline.json");
  const json j = json::parse(in, nullptr, false);
  sh.pausedAll = pausedAll_ = server_json::flag(j, "paused");
  std::set<std::string> sources, assets;
  std::set<std::tuple<std::string, std::string, std::string>> movies;
  std::map<std::string, size_t> paths;
  for (const json& row : server_json::array(j, "downloads")) {
    Download d;
    if (!restore(row, d) || sources.count(d.source)) continue;
    const auto path = foldFileName(d.path);
    if (!path.empty()) {
      if (auto it = paths.find(path); it != paths.end()) {
        const auto& x = sh.items[it->second];
        if (x.path != d.path || !x.done() || !d.done() || x.size != d.size || x.oshash != d.oshash) continue;
      }
      if (paths.count(path + ".part")) continue;
    }
    if (d.movie) {
      const auto& m = *d.movie;
      if (assets.count(m.assets) || !movies.emplace(m.server, m.item.id, m.version.id).second) continue;
      if (!m.assets.empty()) assets.insert(m.assets);
    }
    if (!path.empty()) {
      paths.emplace(path, sh.items.size());
      if (!d.done()) paths.emplace(path + ".part", sh.items.size());
    }
    sources.insert(d.source);
    d.id = sh.nextId++;
    sh.items.push_back(std::move(d));
  }
  for (const auto& row : server_json::array(j, "movieProgress")) {
    Shared::Title title{server_json::text(row, "server"), server_json::text(row, "item")};
    if (!hexString(title.first, 32) || title.second.empty() || title.second.size() > 1024 ||
        !validUtf8(title.second)) continue;
    if (auto state = movie_download::progress(row)) {
      state->revision = sh.nextRevision++;
      sh.progress.emplace(std::move(title), *state);
    }
  }
  downloads_ = sh.items;  // the app lock asks for them before the first poll()
  std::printf("Offline: %zu downloads\n", sh.items.size());
  sh.worker = std::thread([&sh] { sh.work(); });
  sh.watcher = std::thread([s = shared_] { s->watch(); });
}

bool Offline::poll(std::vector<Download>& finished) {
  if (Clock::now() >= serversAt_) {
    serversAt_ = Clock::now() + std::chrono::seconds(2);
    std::vector<std::string> hosts;
    for (const remote::Server& s : remote::servers()) hosts.push_back(s.root);
    setServers(hosts);
  }
  Shared& sh = *shared_;
  std::lock_guard lock(sh.mutex);
  finished.clear();
  finished.swap(sh.finished);
  if (sh.version == version_) return !finished.empty();
  version_ = sh.version;
  downloads_ = sh.items;
  drives_ = sh.drives;
  down_ = sh.down;
  stashDown_ = sh.stashDown;
  servers_ = sh.hosts;
  ++generation_;
  bySource_.clear();
  byPath_.clear();
  byHash_.clear();
  for (size_t i = 0; i < downloads_.size(); ++i) {
    const Download& d = downloads_[i];
    bySource_.emplace(d.source, i);
    if (!d.path.empty()) {
      auto [it, added] = byPath_.emplace(d.path, i);
      if (!added && !d.movie && downloads_[it->second].movie) it->second = i;
    }
    if (d.movie) continue;  // Never substitute a server title for a bare oshash.
    // A copy there now first.
    if (!d.oshash.empty() && (!byHash_.count(d.oshash) || d.present())) byHash_[d.oshash] = i;
  }
  return true;
}

const Offline::Drive* Offline::drive(const std::string& root) const {
  for (const Drive& d : drives_)
    if (d.root == root) return &d;
  return nullptr;
}

uint64_t Offline::pending(const std::string& root) const {
  uint64_t bytes = 0;
  for (const Download& d : downloads_)
    if (d.root == root && !d.done() && d.size > d.copied) bytes += d.size - d.copied;
  return bytes;
}

const Offline::Download* Offline::find(const std::string& path, const std::string& oshash) const {
  for (const auto* map : {&bySource_, &byPath_}) {
    const auto it = map->find(path);
    if (it != map->end()) return &downloads_[it->second];
  }
  if (oshash.empty()) return nullptr;
  const auto it = byHash_.find(oshash);
  return it != byHash_.end() ? &downloads_[it->second] : nullptr;
}

std::string Offline::copyOf(const std::string& path, const std::string& oshash) const {
  if (movieSource(path)) return {};
  const Download* d = find(path, oshash);
  if ((!d || !d->present()) && !oshash.empty()) {
    const auto it = byHash_.find(oshash);
    d = it != byHash_.end() ? &downloads_[it->second] : nullptr;
  }
  return d && d->present() ? d->path : std::string();
}

void Offline::add(const std::string& location, uint64_t size, const std::string& oshash,
                  const std::string& root) {
  const std::string source = isStashScene(location) ? stashSource(location) : location;
  if (source.empty() || movieSource(source)) return;
  // offline.json keeps the source and the copy's path exactly, as UTF-8.
  if (!validUtf8(source) || !validUtf8(root)) {
    std::printf("Offline: a video's name or its drive's path isn't UTF-8; not queued\n");
    return;
  }
  Download d;
  d.source = source;
  d.root = root;
  d.size = size;
  d.oshash = oshash;
  shared_->enqueue(std::move(d));
}

void Offline::Shared::enqueue(Download d) {
  std::lock_guard lock(mutex);
  if (quit) return;
  for (const auto& row : items) {
    if (row.source == d.source || row.path == d.source) return;
    if (d.movie && sameMovie(row, d.movie->play())) return;
  }
  d.id = nextId++;
  if (remote::isRemote(d.source)) hosts.insert(remote::root(d.source));
  items.insert(std::find_if(items.begin(), items.end(), [](const Download& x) { return x.done(); }),
               std::move(d));
  changed();
  wake.notify_all();
  watchWake.notify_all();
}

void Offline::setMovieTv(const std::string& id, MovieSource source) {
  Shared& sh = *shared_;
  std::lock_guard lock(sh.mutex);
  if (sh.current && sh.current->access) {
    const auto* row = sh.item(sh.current->id);
    if (row && row->movie && row->movie->server == id) sh.cancelRead();
  }
  sh.accounts[id] = std::move(source);
  Wait why = Wait::Server;
  const auto next = sh.movieAccess(id, &why);
  for (auto& row : sh.items) {
    if (!row.movie || row.movie->server != id || row.done() || row.is<Failed>()) continue;
    if (!next) row.state = Waiting{why};
    else if (row.is<Waiting>()) row.state = Queued{};
  }
  ++sh.version;
  sh.wake.notify_all();
}

void Offline::addMovie(const MovieTvPlay& play, const MovieTvTitle& title, const std::string& root) {
  if (play.server.empty() || !drive(root) || !validUtf8(root)) return;
  std::shared_ptr<MovieTvAccess> access;
  {
    std::lock_guard lock(shared_->mutex);
    access = shared_->movieAccess(play.server);
  }
  if (!access) return;
  Download d;
  d.movie = movie_download::describe(play, access->service(), title);
  if (!d.movie || !access->allows(d.movie->item.section)) return;
  d.source = d.movie->source();
  d.size = d.movie->version.parts.front().bytes;
  d.root = root;
  shared_->enqueue(std::move(d));
}

const Offline::Download* Offline::findMovie(const MovieTvPlay& play) const {
  for (const auto& row : downloads_)
    if (sameMovie(row, play)) return &row;
  return nullptr;
}

const MovieTvCopy* Offline::movieAt(const std::string& path) const {
  const MovieTvCopy* movie = nullptr;
  for (const auto& row : downloads_) {
    if (row.path != path || !row.present()) continue;
    if (!row.movie || movie) return nullptr;
    movie = row.movie.get();
  }
  return movie;
}

// Called under mutex. Only the final reference releases the video and
// companions. A cancelled attempt never owns the file it hoped to reuse.
bool Offline::Shared::erase(int64_t id) {
  auto it = std::find_if(items.begin(), items.end(), [&](const Download& x) { return x.id == id; });
  if (it == items.end()) return false;
  Download d = std::move(*it);
  items.erase(it);
  changed();
  wake.notify_all();
  if (!d.done()) {
    if (current && current->id == id) cancelCurrent();
    else if (!d.path.empty()) deleting.push_back(d.path + ".part");
    return false;
  }
  finished.erase(std::remove_if(finished.begin(), finished.end(),
                                [&](const auto& x) { return x.id == id; }), finished.end());
  if (d.movie) {
    const Title title{d.movie->server, d.movie->item.id};
    auto state = progress.find(title);
    if (state != progress.end() && !state->second.pending && !hasCopy(title)) progress.erase(state);
  }
  const bool last = std::none_of(items.begin(), items.end(), [&](const Download& x) { return x.path == d.path; });
  if (!last) d.path.clear();
  removed.push_back(std::move(d));
  return last;
}

void Offline::cancel(int64_t id) {
  std::lock_guard lock(shared_->mutex);
  const auto* d = shared_->item(id);
  if (d && !d->done()) shared_->erase(id);
}

bool Offline::remove(int64_t id) {
  std::lock_guard lock(shared_->mutex);
  const auto* d = shared_->item(id);
  return d && d->done() && shared_->erase(id);
}

void Offline::forgetMovies(const std::string& server, bool removeCopies) {
  auto& sh = *shared_;
  std::lock_guard lock(sh.mutex);
  sh.accounts.erase(server);
  std::vector<int64_t> releases;
  for (const auto& d : sh.items)
    if (d.movie && d.movie->server == server && (removeCopies || !d.done())) releases.push_back(d.id);
  for (auto id : releases) sh.erase(id);
  if (removeCopies) {
    for (auto it = sh.progress.begin(); it != sh.progress.end();)
      it = it->first.first == server ? sh.progress.erase(it) : std::next(it);
    sh.changed();
  }
  sh.wake.notify_all();
}

Offline::Movies Offline::movies() const {
  Movies result;
  result.shared_ = shared_;
  return result;
}

void Offline::hide(std::set<int64_t> ids) {
  std::lock_guard lock(shared_->mutex);
  shared_->hidden = std::move(ids);
}

std::optional<Offline::Download> Offline::Movies::copy(const MovieTvPlay& play) const {
  if (auto sh = shared_.lock()) {
    std::lock_guard lock(sh->mutex);
    if (!sh->quit)
      for (const auto& d : sh->items)
        if (d.present() && sameMovie(d, play) && !sh->hidden.count(d.id)) return d;
  }
  return {};
}

std::shared_ptr<const MovieTvCopy> Offline::Movies::recorded(const MovieTvPlay& play) const {
  if (auto sh = shared_.lock()) {
    std::lock_guard lock(sh->mutex);
    if (!sh->quit)
      for (const auto& d : sh->items)
        if (d.done() && sameMovie(d, play)) return d.movie;
  }
  return {};
}

bool Offline::Movies::present(int64_t id) const {
  auto sh = shared_.lock();
  if (!sh) return false;
  std::lock_guard lock(sh->mutex);
  auto* d = sh->item(id);
  return !sh->quit && d && d->movie && d->present();
}

std::optional<MovieTvPlay> Offline::Movies::neighbor(const std::string& server, const MovieTvItem& episode,
                                                     int steps) const {
  auto sh = shared_.lock();
  if (!sh || episode.showId.empty() || episode.seasonId.empty() || episode.episode <= 0) return {};
  std::lock_guard lock(sh->mutex);
  const MovieTvCopy* next = nullptr;
  const int direction = steps < 0 ? -1 : 1;
  for (int number = episode.episode; steps; steps -= direction) {
    number += direction;
    next = nullptr;
    for (const auto& d : sh->items) {
      if (!d.movie || !d.present() || d.movie->server != server || sh->hidden.count(d.id)) continue;
      const auto& item = d.movie->item;
      if (item.type != MovieTvItem::Type::Episode || item.showId != episode.showId ||
          item.seasonId != episode.seasonId || item.episode != number) continue;
      if (next) return {};
      next = d.movie.get();
    }
    if (!next) return {};
  }
  return next ? std::optional(next->play()) : std::nullopt;
}

std::optional<MovieTvProgress> Offline::Movies::progress(const MovieTvPlay& play) const {
  if (auto sh = shared_.lock()) {
    std::lock_guard lock(sh->mutex);
    auto it = sh->progress.find({play.server, play.item});
    if (!sh->quit && it != sh->progress.end()) return it->second;
  }
  return {};
}

std::vector<MovieTvPlay> Offline::Movies::pending(const std::string& server) const {
  std::vector<MovieTvPlay> result;
  if (auto sh = shared_.lock()) {
    std::lock_guard lock(sh->mutex);
    if (!sh->quit)
      for (const auto& [title, state] : sh->progress)
        if (title.first == server && state.pending) result.push_back({server, title.second});
  }
  return result;
}

bool Offline::Movies::replace(const MovieTvPlay& play, const MovieTvProgress& next) const {
  auto sh = shared_.lock();
  if (!sh) return false;
  std::lock_guard lock(sh->mutex);
  auto it = sh->progress.find({play.server, play.item});
  if (sh->quit || it == sh->progress.end() || it->second.revision != next.revision) return false;
  if (it->second.pending && !next.pending && it->second.siblings && !sh->hasCopy(it->first)) {
    sh->progress.erase(it);
  } else {
    it->second = next;
    it->second.revision = sh->nextRevision++;
  }
  sh->dirty = true;
  sh->wake.notify_all();
  return true;
}

void Offline::retry(int64_t id) {
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    Download* d = sh.item(id);
    if (!d || !d->is<Failed>()) return;
    d->state = Queued{};
    sh.changed();
  }
  sh.wake.notify_all();
}

void Offline::pauseAll(bool paused) {
  pausedAll_ = paused;
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    sh.pausedAll = paused;
    if (paused) sh.cancelRead();
    sh.changed();
  }
  sh.wake.notify_all();
}

void Offline::setScripts(bool on) { shared_->scripts = on; }

void Offline::setPlaying(bool playing) {
  if (playing == playing_) return;
  playing_ = playing;
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    sh.playing = playing;
    if (playing) sh.cancelRead();
    ++sh.version;  // held ones show as paused or queued now (paused())
  }
  sh.wake.notify_all();
}

void Offline::drivesChanged() {
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    sh.rescan = true;
    for (Download& d : sh.items) {
      if (const Waiting* w = std::get_if<Waiting>(&d.state); w && w->why == Wait::Drive)
        d.state = Queued{};
    }
    ++sh.version;
  }
  sh.wake.notify_all();
}

void Offline::setServers(const std::vector<std::string>& hosts) {
  Shared& sh = *shared_;
  std::set<std::string> wanted(hosts.begin(), hosts.end());
  {
    std::lock_guard lock(sh.mutex);
    for (const Download& d : sh.items)
      if (!d.done() && remote::isRemote(d.source)) wanted.insert(remote::root(d.source));
    if (wanted == sh.hosts) return;
    sh.hosts = std::move(wanted);
    ++sh.version;
  }
  sh.watchWake.notify_all();
}

void Offline::watchStash(bool watch) {
  if (watch == watchStash_) return;
  watchStash_ = watch;
  {
    std::lock_guard lock(shared_->mutex);
    shared_->watchStash = watch;
  }
  shared_->watchWake.notify_all();
}

bool Offline::serverDown(const std::string& location) const {
  if (movieSource(location)) {
    const auto* row = find(location);
    if (!row || !row->movie) return true;
    std::lock_guard lock(shared_->mutex);
    return !shared_->movieAccess(row->movie->server);
  }
  if (isStashScene(location) || isStashSource(location)) return stashDown_;
  return !down_.empty() && remote::isRemote(location) && down_.count(remote::root(location));
}

bool Offline::allServersDown() const {
  if (servers_.empty()) return false;
  return std::all_of(servers_.begin(), servers_.end(),
                     [&](const std::string& h) { return down_.count(h) > 0; });
}
