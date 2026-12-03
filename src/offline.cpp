#include "offline.h"

#include "file_util.h"
#include "funscript.h"
#include "oshash.h"
#include "removable_drives.h"
#include "app_dirs.h"
#include "remote.h"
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

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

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
  int64_t nextId = 1;
  std::vector<Drive> drives;
  std::set<std::string> hosts, down;  // the servers to ask, and those that don't answer (roots)
  std::vector<Download> finished;
  std::vector<std::string> deleting;  // files of downloads cancelled or removed
  uint64_t version = 1;
  bool dirty = false;      // offline.json is to be written
  // The download being copied, whether it has been cancelled, and its
  // source's reader while one is open (to stop a read under way).
  struct Current {
    int64_t id = 0;
    bool cancelled = false;
    remote::Reader* reader = nullptr;
    StashReader* stashReader = nullptr;
  };
  std::optional<Current> current;
  std::thread worker, watcher;

  Download* item(int64_t id) {
    for (Download& d : items)
      if (d.id == id) return &d;
    return nullptr;
  }
  void changed() {
    ++version;
    dirty = true;
  }
  void cancelRead() {
    if (!current) return;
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
    bool failed = false;
    bool unread = false;  // the source's fault, not the copy's
    bool sourceChanged = false;
  };

  void work();
  void watch();
  void scan();
  void save();
  void copy(Download& d);
  std::optional<FileFingerprint> checkSource(const Download& d);
  void chooseName(Download& d, const fs::path& folder);
  int openPart(const Download& d, const FileFingerprint& source, bool same, const struct statvfs& room,
               uint64_t& offset);
  SourceReader openSource(const Download& d, const FileFingerprint& source, uint64_t offset);
  Copied copyBytes(const Download& d, uint64_t size, SourceReader& in, int out, uint64_t& offset);
  void leave(const Download& d, const Copied& copied, uint64_t offset);
  void finish(const Download& d, const FileFingerprint& source, const fs::path& folder);
  std::vector<std::string> copySubtitles(const Download& d, const fs::path& folder);
  bool removeQueued();
  void settle();
};

// offline.json: what a download needs to continue, nothing about its progress
// (its .part file's length is that).
void Offline::Shared::save() {
  json list = json::array();
  bool paused;
  {
    std::lock_guard lock(mutex);
    // Not while files of downloads no longer listed are still to be deleted: a kill then leaves a
    // cancelled download listed, not its files with nothing naming them. A deletion that fails
    // is not tried again.
    if (!dirty || !deleting.empty() || (current && current->cancelled)) return;
    dirty = false;
    paused = pausedAll;
    for (const Download& d : items) {
      const Done* done = std::get_if<Done>(&d.state);
      list.push_back({{"source", d.source}, {"root", d.root}, {"path", d.path},
                      {"oshash", d.oshash}, {"size", d.size}, {"mtime", d.mtime},
                      {"done", done ? done->at : int64_t(0)}, {"subtitles", d.subtitles}});
    }
  }
  const fs::path dir = dataDir();
  std::error_code ec;
  fs::create_directories(dir, ec);
  // Its strings are UTF-8: add() checks a source and its drive, and paths and subtitles are
  // made of those and of names checked in copy() or parsed from JSON (Stash's, or this file
  // read back). replace is the last guard, as an exception here would end the app.
  const json all{{"paused", paused}, {"downloads", list}};
  replaceFile(dir / "offline.json", all.dump(1, ' ', false, json::error_handler_t::replace) + '\n');
}

// Deletes the files in `deleting`; whether there were any.
bool Offline::Shared::removeQueued() {
  std::vector<std::string> doomed;
  {
    std::lock_guard lock(mutex);
    doomed.swap(deleting);
  }
  std::error_code ec;
  for (const std::string& path : doomed) fs::remove(path, ec);
  return !doomed.empty();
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
    struct statvfs st;
    if (statvfs(d.root.c_str(), &st) != 0) continue;
    d.total = static_cast<uint64_t>(st.f_blocks) * st.f_frsize;
    d.free = static_cast<uint64_t>(st.f_bavail) * st.f_frsize;
  }
  std::vector<std::pair<int64_t, std::string>> done;
  {
    std::lock_guard lock(mutex);
    for (const Download& d : items)
      if (d.done()) done.emplace_back(d.id, d.path);
  }
  std::map<int64_t, bool> there;
  for (const auto& [id, path] : done) there[id] = exists(path);
  std::lock_guard lock(mutex);
  bool changes = found.size() != drives.size();
  for (size_t i = 0; i < found.size() && !changes; ++i)
    changes = found[i].root != drives[i].root || found[i].free / kChunk != drives[i].free / kChunk;
  for (Download& d : items) {
    const auto it = there.find(d.id);
    Done* done = std::get_if<Done>(&d.state);
    if (it == there.end() || !done || it->second == done->present) continue;
    done->present = it->second;
    changes = true;
  }
  for (Drive& drive : found)
    for (const Download& d : items)
      if (d.root == drive.root && d.present()) drive.used += d.size;
  drives = std::move(found);
  if (changes) ++version;
}

void Offline::Shared::work() {
  runInBackground(Background::Cpu);
  std::map<int64_t, Clock::time_point> retryAt;
  auto scanned = Clock::time_point{};
  for (;;) {
    bool stop, rescanNow;
    {
      std::lock_guard lock(mutex);
      stop = quit;
      rescanNow = std::exchange(rescan, false);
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
      const Download* pick = nullptr;
      if (!pausedAll && !playing)
        for (const Download& d : items) {
          if (d.done() || d.is<Failed>()) continue;
          const Waiting* waiting = std::get_if<Waiting>(&d.state);
          const auto at = retryAt.find(d.id);
          if (waiting && at != retryAt.end() && at->second > Clock::now()) continue;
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
      current = Current{next.id};
    }
    copy(next);
    std::lock_guard lock(mutex);
    // Cancelled while it was copied, at whatever step: its .part is of no use.
    if (current->cancelled && !next.path.empty()) deleting.push_back(next.path + ".part");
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
  if (!source) return;
  struct statvfs room;
  if (statvfs(d.root.c_str(), &room) != 0) {
    wait(d.id, Wait::Drive);
    return;
  }
  const fs::path folder = fs::path(d.root) / kFolder;
  std::error_code ec;
  fs::create_directories(folder, ec);
  const bool same = d.size == source->size && d.mtime == source->mtime && !d.path.empty();
  if (d.path.empty() || exists(d.path)) chooseName(d, folder);
  uint64_t offset = 0;
  const int out = openPart(d, *source, same, room, offset);
  if (out < 0) return;
  SourceReader in = openSource(d, *source, offset);
  const Copied copied = copyBytes(d, source->size, in, out, offset);
  ::fdatasync(out);
  ::close(out);
  if (copied.outcome != Outcome::Copying || copied.failed || offset < source->size) {
    leave(d, copied, offset);
    return;
  }
  finish(d, *source, folder);
}

// The source as it is now; a source changed since its copy started is
// copied from the start. None if there is nothing to copy now: it can't be
// read, or a copy of the same video is done already (this one is dropped).
std::optional<FileFingerprint> Offline::Shared::checkSource(const Download& d) {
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
  std::lock_guard lock(mutex);
  for (const Download& other : items)
    if (other.id != d.id && other.oshash == source.oshash && other.done()) {
      items.erase(std::remove_if(items.begin(), items.end(),
                                 [&](const Download& x) { return x.id == d.id; }), items.end());
      if (!d.path.empty()) deleting.push_back(d.path + ".part");
      changed();
      return std::nullopt;
    }
  return source;
}

// Its name: the source's, or "Name (2).ext" when that is taken.
void Offline::Shared::chooseName(Download& d, const fs::path& folder) {
  const std::string name = fileName(d.source), base = stem(name),
                    ext = fs::path(name).extension().string();
  std::lock_guard lock(mutex);
  for (int n = 1;; ++n) {
    const std::string path =
        (folder / (n == 1 ? name : base + " (" + std::to_string(n) + ")" + ext)).string();
    // A path still to be deleted is taken as well: its deletion would hit this copy's file.
    // Without regard to case, as an exFAT, FAT or NTFS drive holds names.
    const std::string folded = foldFileName(path);
    auto other = [&](const Download& x) {
      return x.id != d.id && foldFileName(x.path) == folded;
    };
    auto doomed = [&](const std::string& x) {
      const std::string queued = foldFileName(x);
      return queued == folded || queued == folded + ".part";
    };
    const bool taken = exists(path) || exists(path + ".part") ||
                       std::any_of(items.begin(), items.end(), other) ||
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
int Offline::Shared::openPart(const Download& d, const FileFingerprint& source, bool same,
                              const struct statvfs& room, uint64_t& offset) {
  const std::string part = d.path + ".part";
  offset = 0;
  if (same) {
    struct stat st;
    if (::stat(part.c_str(), &st) == 0)
      offset = static_cast<uint64_t>(st.st_size) > kRewrite ? st.st_size - kRewrite : 0;
  }
  offset = std::min<uint64_t>(offset, source.size);
  const uint64_t free = static_cast<uint64_t>(room.f_bavail) * room.f_frsize;
  if (free < source.size - offset + kSpare) {
    fail(d.id, Failure::NoRoom);
    return -1;
  }
  const int out = ::open(part.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
  if (out < 0 || ::ftruncate(out, static_cast<off_t>(offset)) != 0) {
    if (out >= 0) ::close(out);
    wait(d.id, Wait::Drive);
    return -1;
  }
  if (!update(d.id, [&](Download& item) {
        const bool persist = item.path != d.path || item.size != source.size ||
                             item.mtime != source.mtime || item.oshash != source.oshash;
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
  } else if (isStashSource(d.source)) {
    in.streamed = StashReader::open(d.source, offset, source);
    std::lock_guard lock(mutex);
    if (quit || current->cancelled || pausedAll || playing) in.streamed.reset();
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
  const bool local = !isStashSource(d.source) && !remote::isRemote(d.source);
  std::vector<char> buffer(kChunk);
  Copied copied;
  copied.failed = !in.remote && !in.streamed && in.in < 0;
  copied.unread = local && copied.failed;
  uint64_t synced = offset;
  auto windowStart = Clock::now();
  uint64_t windowBytes = 0;
  double speed = 0;
  auto lastShown = Clock::now();
  while (!copied.failed && offset < size) {
    {
      std::lock_guard lock(mutex);
      if (current->cancelled || quit) copied.outcome = Outcome::Cancelled;
      else if (pausedAll || playing) copied.outcome = Outcome::Stopped;
    }
    if (copied.outcome != Outcome::Copying) break;
    const uint64_t want = std::min<uint64_t>(kChunk, size - offset);
    const int64_t n = in.remote     ? in.remote->read(buffer.data(), want)
                      : in.streamed ? in.streamed->read(buffer.data(), want)
                                    : ::pread(in.in, buffer.data(), want, static_cast<off_t>(offset));
    if (n <= 0) {
      copied.failed = true;
      copied.unread = local;
      break;
    }
    for (int64_t at = 0; at < n;) {
      const ssize_t w = ::pwrite(out, buffer.data() + at, n - at, static_cast<off_t>(offset + at));
      if (w <= 0) {
        copied.failed = true;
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
    else if (copied.failed && (pausedAll || playing)) copied.outcome = Outcome::Stopped;
  }
  copied.sourceChanged = in.streamed && in.streamed->changed();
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
  if (copied.sourceChanged) {  // copied again from the start, at once
    std::printf("Offline: a download's source changed; starting it again\n");
    update(d.id, [&](Download& item) { item.state = Queued{}; });
    return;
  }
  const bool driveThere = exists(d.root);
  wait(d.id, !driveThere ? Wait::Drive : copied.unread ? Wait::Unreadable : Wait::Server);
}

// A copy read to its end: checked, given its name, its subtitles beside it, and done.
void Offline::Shared::finish(const Download& d, const FileFingerprint& source, const fs::path& folder) {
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
  fs::rename(part, d.path, ec);
  if (ec) {
    wait(d.id, Wait::Drive);
    return;
  }
  const std::vector<std::string> subtitles = copySubtitles(d, folder);
  struct stat st {};
  ::stat(d.path.c_str(), &st);
  std::lock_guard lock(mutex);
  Download* item = this->item(d.id);
  if (!item) {  // cancelled meanwhile
    deleting.push_back(d.path);
    for (const std::string& sub : subtitles) deleting.push_back(sub);
    return;
  }
  item->state = Done{unixNow(), true};
  item->copied = item->size;
  item->subtitles = subtitles;
  Download f = *item;
  f.mtime = st.st_mtime;  // the copy's, for the library
  finished.push_back(f);
  // Done ones after those to go.
  std::stable_partition(items.begin(), items.end(),
                        [](const Download& x) { return !x.done(); });
  changed();
  std::printf("Offline: a download finished\n");
}

// Subtitles beside it with its name, under the copy's; Stash's captions as
// WebVTT, as it serves them. The files written.
std::vector<std::string> Offline::Shared::copySubtitles(const Download& d, const fs::path& folder) {
  const bool stash = isStashSource(d.source);
  std::vector<std::string> subtitles, beside;
  if (remote::isRemote(d.source)) beside = remote::subtitlesBeside(d.source);
  else if (!stash) beside = localSubtitles(d.source);
  const std::string sourceStem = stem(fileName(d.source)), copyStem = stem(fileName(d.path));
  auto keep = [&](const std::string& name, const std::string& bytes) {
    const std::string target = (folder / name).string();
    if (exists(target)) return;
    std::ofstream file(target, std::ios::binary);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (file) subtitles.push_back(target);
  };
  for (const std::string& sub : beside) {
    const std::string name = fileName(sub),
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
  if (j.is_object() && j.contains("downloads") && j["downloads"].is_array()) {
    sh.pausedAll = pausedAll_ = j.value("paused", false);
    for (const json& e : j["downloads"]) {
      if (!e.is_object() || !e.contains("source") || !e["source"].is_string()) continue;
      Download d;
      d.id = sh.nextId++;
      d.source = e["source"];
      d.root = e.value("root", homeDir());
      d.path = e.value("path", "");
      d.oshash = e.value("oshash", "");
      d.size = e.value("size", uint64_t(0));
      d.mtime = e.value("mtime", int64_t(0));
      if (e.contains("subtitles") && e["subtitles"].is_array())
        for (const json& s : e["subtitles"])
          if (s.is_string()) d.subtitles.push_back(s);
      // Whether its copy is there, the worker's first scan says.
      if (const int64_t doneAt = e.value("done", int64_t(0))) {
        d.state = Done{doneAt, false};
        d.copied = d.size;
      }
      sh.items.push_back(std::move(d));
    }
    std::printf("Offline: %zu downloads\n", sh.items.size());
  }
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
    if (!d.path.empty()) byPath_.emplace(d.path, i);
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

int Offline::toGo() const {
  int n = 0;
  for (const Download& d : downloads_) n += !d.done();
  return n;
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
  if (source.empty() || find(source, oshash)) return;
  // offline.json keeps the source and the copy's path exactly, as UTF-8.
  if (!validUtf8(source) || !validUtf8(root)) {
    std::printf("Offline: a video's name or its drive's path isn't UTF-8; not queued\n");
    return;
  }
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    if (std::any_of(sh.items.begin(), sh.items.end(),
                    [&](const Download& d) { return d.source == source; }))
      return;
    Download d;
    d.id = sh.nextId++;
    d.source = source;
    d.root = root;
    d.size = size;
    d.oshash = oshash;
    sh.items.insert(std::find_if(sh.items.begin(), sh.items.end(),
                                 [](const Download& x) { return x.done(); }),
                    d);
    sh.changed();
    if (remote::isRemote(source)) sh.hosts.insert(remote::root(source));
  }
  sh.wake.notify_all();
  sh.watchWake.notify_all();
}

void Offline::cancel(int64_t id) {
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    const Download* d = sh.item(id);
    if (!d || d->done()) return;
    if (sh.current && sh.current->id == id) {
      sh.cancelCurrent();
    } else if (!d->path.empty()) {
      sh.deleting.push_back(d->path + ".part");
    }
    sh.items.erase(std::remove_if(sh.items.begin(), sh.items.end(),
                                  [&](const Download& x) { return x.id == id; }), sh.items.end());
    sh.changed();
  }
  sh.wake.notify_all();
}

void Offline::remove(int64_t id) {
  Shared& sh = *shared_;
  {
    std::lock_guard lock(sh.mutex);
    const Download* d = sh.item(id);
    if (!d || !d->done()) return;
    sh.deleting.push_back(d->path);
    for (const std::string& sub : d->subtitles) sh.deleting.push_back(sub);
    sh.items.erase(std::remove_if(sh.items.begin(), sh.items.end(),
                                  [&](const Download& x) { return x.id == id; }), sh.items.end());
    sh.changed();
  }
  sh.wake.notify_all();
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
    for (Download& d : sh.items)
      if (const Waiting* w = std::get_if<Waiting>(&d.state); w && w->why == Wait::Drive)
        d.state = Queued{};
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
  if (isStashScene(location) || isStashSource(location)) return stashDown_;
  return !down_.empty() && remote::isRemote(location) && down_.count(remote::root(location));
}

bool Offline::allServersDown() const {
  if (servers_.empty()) return false;
  return std::all_of(servers_.begin(), servers_.end(),
                     [&](const std::string& h) { return down_.count(h) > 0; });
}
