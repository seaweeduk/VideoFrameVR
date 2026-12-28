// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "file_util.h"

#include "location.h"
#include "offline.h"
#include "stash_text.h"
#include "remote.h"

#include <fcntl.h>
#include <glib.h>
#include <locale.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace {

const fs::path workingDirectory = [] {
  std::error_code ec;
  return fs::current_path(ec);
}();

bool endsWith(const std::string& s, const char* tail) {
  const size_t n = std::char_traits<char>::length(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// The extension as fs::path::extension() finds it (none for ".bashrc"), in
// any case; a link's in its file name, not in its query. Without making a
// path: the frame loop asks every frame.
bool hasExtension(const std::string& p, std::initializer_list<const char*> extensions) {
  if (isLink(p)) return hasExtension(linkFileName(p), extensions);
  const size_t name = p.find_last_of('/') + 1, dot = p.find_last_of('.');
  if (dot == std::string::npos || dot <= name) return false;
  return std::any_of(extensions.begin(), extensions.end(), [&](const char* e) {
    return std::equal(p.begin() + dot, p.end(), e, e + std::strlen(e),
                      [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
  });
}

}  // namespace

std::string normalLocalPath(const std::string& path) {
  if (path.empty()) return path;
  // Paths from the file browser are already in this form.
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

std::string lowerCase(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool isVideoFile(const fs::path& p) {
  return hasExtension(p.native(), {".mp4", ".mkv", ".mk3d", ".webm", ".mov", ".avi", ".m4v", ".ts", ".m2ts",
                                   ".mts", ".wmv", ".asf", ".flv", ".mpg", ".mpeg", ".3gp", ".ogv", ".iso"});
}

bool isTransportStream(const std::string& location) {
  return hasExtension(location, {".ts", ".m2ts", ".mts", ".iso"});
}

bool isPartialDownload(const std::string& location) {
  if (!hasExtension(location, {".part", ".crdownload", ".opdownload"}) || isStream(location))
    return false;
  const size_t dot = location.find_last_of('.'), slash = location.find_last_of('/');
  const std::string inner = location.substr(0, dot);
  if (!isVideoFile(inner) || hasExtension(inner, {".iso"})) return false;
  const size_t folder = slash == std::string::npos ? 0 : location.find_last_of('/', slash - 1) + 1;
  return slash == std::string::npos || slash == 0 ||
         location.compare(folder, slash - folder, Offline::kFolder) != 0;
}

bool isListedPartial(const std::string& location) {
  return isPartialDownload(location) && (!remote::isRemote(location) || lowerCase(location.substr(0, 6)) == "smb://");
}

bool subtitleBelongsTo(const std::string& video, const std::string& subtitle) {
  const fs::path name = fs::path(video).filename();
  const std::string base = composeAccents(foldFileName((isPartialDownload(video) ? name.stem() : name).stem().string()));
  const std::string other = composeAccents(foldFileName(fs::path(subtitle).stem().string()));
  return other == base || (other.size() > base.size() + 1 && other[base.size()] == '.' &&
                           other.compare(0, base.size(), base) == 0);
}

std::vector<std::string> localSubtitles(const std::string& video) {
  std::vector<std::string> paths;
  std::error_code ec;
  for (fs::directory_iterator it(fs::path(video).parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (isSubtitleFile(name) && subtitleBelongsTo(video, name)) paths.push_back(it->path().string());
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

bool isPhotoFile(const fs::path& p) { return isPhotoFile(p.native()); }

bool isPhotoFile(const std::string& p) {
  return hasExtension(p, {".jpg", ".jpeg", ".jfif", ".png", ".webp", ".bmp", ".gif", ".tif", ".tiff",
                          ".avif", ".heic", ".heif", ".hif"});
}

bool isSubtitleFile(const fs::path& p) {
  return hasExtension(p.native(), {".srt", ".ass", ".ssa", ".vtt", ".sub", ".sup"});
}

bool fileNameLess(const std::string& a, const std::string& b) {
  return fileNameSortKey(foldFileName(a)) < fileNameSortKey(foldFileName(b));
}

bool binOrLost(const std::string& name) {
  const std::string lower = lowerCase(name);
  return lower == "lost+found" || lower == ".trash" || lower.rfind(".trash-", 0) == 0 ||
         lower == ".trashes" || lower == "$recycle.bin" || lower == "recycler" || lower == "recycled" ||
         lower == ".recycle" || lower == "#recycle" || lower == "@recycle";
}

bool dotName(const std::string& name) { return !name.empty() && name[0] == '.'; }

bool macSidecar(const std::string& name) { return name.compare(0, 2, "._") == 0; }

std::string withoutLinks(const std::string& folder) {
  std::error_code ec;
  if (folder.empty() || folder[0] != '/') return {};
  std::string real = fs::canonical(folder, ec).string();
  return ec || real == folder ? std::string() : real;
}

bool validUtf8(const std::string& s) {
  return g_utf8_validate(s.data(), static_cast<gssize>(s.size()), nullptr);
}

std::string foldFileName(const std::string& name) {
  if (validUtf8(name)) return stashFold(name);
  std::string folded = name;
  for (char& c : folded)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return folded;
}

std::string composeAccents(const std::string& name) {
  gchar* composed = g_utf8_normalize(name.data(), static_cast<gssize>(name.size()), G_NORMALIZE_NFC);
  std::string result = composed ? composed : name;
  g_free(composed);
  return result;
}

std::string fileNameSortKey(const std::string& folded) {
  if (!validUtf8(folded)) return folded;
  // As file managers sort: numbers by their value (ep2 before ep10), and
  // a name before its longer ones (ep.mp4 before ep1.mp4). The user's
  // collation, without changing the render thread's locale.
  static const locale_t locale = newlocale(LC_COLLATE_MASK | LC_CTYPE_MASK, "", nullptr);
  const locale_t previous = locale ? uselocale(locale) : nullptr;
  gchar* key = g_utf8_collate_key_for_filename(folded.data(), static_cast<gssize>(folded.size()));
  std::string result = key;
  g_free(key);
  if (locale) uselocale(previous);
  return result;
}

namespace {

// The last listing, reused for a few seconds: a slideshow asks for the next
// photo every few seconds, and listing a big folder on a network share takes
// a noticeable moment.
struct Listing {
  std::string folder;
  bool photos = false;
  std::chrono::steady_clock::time_point when;
  std::vector<std::string> names;
};
struct ListingCache {
  std::mutex mutex;
  Listing listing;
  unsigned generation = 0;
  std::string shownFolder;  // showFolderOrder()'s
  std::vector<std::string> shown;
};
const auto mediaCache = std::make_shared<ListingCache>();

// The videos (or photos) in the folder of `current`, hidden ones too, in
// file browser order.
std::vector<std::string> sameKindNames(const std::string& current, ListingCache& shared) {
  const bool photos = isPhotoFile(current);
  const std::string folder = parentFolder(current);
  const auto now = std::chrono::steady_clock::now();
  unsigned generation;
  {
    std::lock_guard<std::mutex> lock(shared.mutex);
    generation = shared.generation;
    const Listing& cache = shared.listing;
    if (cache.folder == folder && cache.photos == photos &&
        now - cache.when < std::chrono::seconds(10))
      return cache.names;
  }
  std::vector<std::string> names;
  std::error_code ec;
  if (remote::isRemote(current)) {
    std::vector<remote::Entry> entries;
    if (remote::list(folder, entries) != remote::Status::Ok) return {};
    for (const auto& item : entries)
      if (!item.folder && !item.name.empty() && !macSidecar(item.name) &&
          (photos ? isPhotoFile(item.name)
                  : isVideoFile(item.name) || isListedPartial(folder + "/" + item.name)))
        names.push_back(item.name);
  } else for (fs::directory_iterator it(folder, ec), end; !ec && it != end;
       it.increment(ec)) {
    const auto& item = *it;
    std::error_code typeError;
    const std::string name = item.path().filename().string();
    if (!name.empty() && !macSidecar(name) && item.is_regular_file(typeError) &&
        (photos ? isPhotoFile(item.path()) : isVideoFile(item.path()) || isListedPartial(item.path())))
      names.push_back(name);
  }
  if (ec) return {};
  std::vector<std::pair<std::string, std::string>> keyed;
  keyed.reserve(names.size());
  for (std::string& name : names)
    keyed.emplace_back(fileNameSortKey(foldFileName(name)), std::move(name));
  std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  names.clear();
  for (auto& item : keyed) names.push_back(std::move(item.second));
  {
    std::lock_guard<std::mutex> lock(shared.mutex);
    if (generation == shared.generation)
      shared.listing = {folder, photos, now, names};
  }
  return names;
}

}  // namespace

void forgetFolderListing() {
  std::lock_guard<std::mutex> lock(mediaCache->mutex);
  mediaCache->listing = Listing();
  ++mediaCache->generation;
}

void showFolderOrder(const std::string& folder, std::vector<std::string> names) {
  std::lock_guard<std::mutex> lock(mediaCache->mutex);
  mediaCache->shownFolder = folder;
  mediaCache->shown = std::move(names);
}

std::string neighborIn(const std::vector<std::string>& list, const std::string& current, int step,
                       const PlayOrder& order) {
  if (order.byItself) {
    std::vector<std::string> finished;
    for (const std::string& entry : list)
      if (entry == current || !isPartialDownload(entry)) finished.push_back(entry);
    PlayOrder rest = order;
    rest.byItself = false;
    return neighborIn(finished, current, step, rest);
  }
  if (!order.shuffle) {
    const long count = static_cast<long>(list.size());
    long i = std::find(list.begin(), list.end(), current) - list.begin();
    if (i == count) return {};
    // An entry listed again (two Stash scenes of one file) counts once, where it is first.
    for (long left = std::abs(step); left > 0;) {
      i += step < 0 ? -1 : 1;
      if (i < 0 || i >= count) return {};
      if (std::find(list.begin(), list.begin() + i, list[i]) == list.begin() + i) --left;
    }
    return list[i];
  }
  // Ordered by a hash of each entry with the seed: entries that come or go
  // leave the order of the others as it was. The start keeps its place when
  // it is gone from the list (deleted meanwhile), so the round still ends there.
  const bool startGone = std::find(list.begin(), list.end(), order.start) == list.end();
  if (startGone && current == order.start) return {};
  std::vector<std::pair<uint64_t, const std::string*>> shuffled;
  shuffled.reserve(list.size() + 1);
  auto add = [&](const std::string& entry) {
    uint64_t h = std::hash<std::string>{}(entry) ^ order.shuffle;  // mixed as splitmix64 does
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
    shuffled.emplace_back(h ^ (h >> 31), &entry);
  };
  for (const std::string& entry : list) add(entry);
  add(order.start);
  std::sort(shuffled.begin(), shuffled.end(), [](const auto& a, const auto& b) {
    return a.first != b.first ? a.first < b.first : *a.second < *b.second;
  });
  // An entry listed again counts once.
  shuffled.erase(std::unique(shuffled.begin(), shuffled.end(),
                             [](const auto& a, const auto& b) { return *a.second == *b.second; }),
                 shuffled.end());
  const auto at = std::find_if(shuffled.begin(), shuffled.end(),
                               [&](const auto& e) { return *e.second == current; });
  if (at == shuffled.end()) return {};
  const long count = static_cast<long>(shuffled.size());
  long i = at - shuffled.begin();
  for (; step > 0; --step) {
    i = (i + 1) % count;
    if (*shuffled[i].second == order.start) return {};
  }
  for (; step < 0; ++step) {
    if (*shuffled[i].second == order.start) return {};
    i = (i + count - 1) % count;
  }
  const std::string& found = *shuffled[i].second;
  return found == current || (startGone && found == order.start) ? std::string() : found;
}

namespace {

// `names` (by name) in the order of `shown`; a download finished since where it
// was unfinished, and names not in it after the others.
void arrangeAsShown(std::vector<std::string>& names, const std::vector<std::string>& shown) {
  if (shown.empty()) return;
  std::unordered_map<std::string, size_t> place;
  for (size_t i = 0; i < shown.size(); ++i) place.emplace(shown[i], i);
  // After every exact name, so one shown keeps its own place.
  for (size_t i = 0; i < shown.size(); ++i)
    if (isPartialDownload(shown[i])) place.emplace(fs::path(shown[i]).stem().string(), i);
  auto at = [&](const std::string& name) {
    const auto found = place.find(name);
    return found == place.end() ? shown.size() : found->second;
  };
  std::stable_sort(names.begin(), names.end(),
                   [&](const std::string& a, const std::string& b) { return at(a) < at(b); });
}

}  // namespace

std::future<std::string> mediaNeighbor(const std::string& current, int step, bool wrap,
                                       PlayOrder order) {
  std::packaged_task<std::string()> task([current, step, wrap, order = std::move(order),
                                          cache = mediaCache]() mutable -> std::string {
    const fs::path path(current);
    const std::string folder = parentFolder(current);
    std::vector<std::string> shown;
    {
      std::lock_guard<std::mutex> lock(cache->mutex);
      if (cache->shownFolder == folder) shown = cache->shown;
    }
    const std::string prefix = folder + (!folder.empty() && folder.back() != '/' ? "/" : "");
    // The listing has names: the start as one, if it is this folder's.
    order.start = order.start.compare(0, prefix.size(), prefix) == 0
                      ? order.start.substr(prefix.size())
                      : std::string();
    auto pick = [&](std::vector<std::string> names) {
      arrangeAsShown(names, shown);
      std::string from = path.filename().string();
      // A partial download that finished meanwhile: from its finished file.
      if (isPartialDownload(current) && std::find(names.begin(), names.end(), from) == names.end())
        from = path.stem().string();
      if (!order.hidden)
        names.erase(std::remove_if(names.begin(), names.end(),
                                   [&](const std::string& name) { return dotName(name) && name != from; }),
                    names.end());
      const std::string name = neighborIn(names, from, step, order);
      if (!name.empty()) return prefix + name;
      return wrap && !names.empty() ? prefix + names.front() : std::string();
    };
    std::string next = pick(sameKindNames(current, *cache));
    // The listing can be 10 s old: a local file deleted or moved since then
    // means listing the folder again.
    std::error_code ec;
    if (!next.empty() && !remote::isRemote(next) && !fs::exists(next, ec)) {
      {
        std::lock_guard<std::mutex> lock(cache->mutex);
        cache->listing = Listing();
        ++cache->generation;
      }
      next = pick(sameKindNames(current, *cache));
    }
    return next;
  });
  auto result = task.get_future();
  std::thread(std::move(task)).detach();
  return result;
}

bool replaceFile(const fs::path& path, const std::string& contents, bool ownerOnly) {
  static std::atomic<unsigned> made{0};
  std::error_code ec;
  fs::path target = path;
  if (fs::is_symlink(path, ec)) {
    // A link whose target can't be found now (a drive not mounted) stays a link.
    const fs::path resolved = fs::canonical(path, ec);
    if (ec) return false;
    target = resolved;
  }
  // A new file each call, never an existing one or a link: another instance may be saving too.
  const fs::path temp = target.string() + ".new." + std::to_string(getpid()) + "." + std::to_string(made++);
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, ownerOnly ? 0600 : 0666);
  if (fd < 0) return false;
  bool ok = !ownerOnly || fchmod(fd, 0600) == 0;
  for (size_t at = 0; ok && at < contents.size();) {
    const auto n = ::write(fd, contents.data() + at, contents.size() - at);
    if (n < 0 && errno == EINTR) continue;
    ok = n > 0;
    if (ok) at += n;
  }
  int synced;
  while ((synced = ::fsync(fd)) != 0 && errno == EINTR) {
  }
  ok = synced == 0 && ok;
  ok = ::close(fd) == 0 && ok;
  if (ok) {
    fs::rename(temp, target, ec);
    ok = !ec;
  }
  if (!ok) {
    fs::remove(temp, ec);
    return false;
  }
  // The rename too, through a power cut. The new file is in place either way.
  const int dir = ::open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir >= 0) {
    ::fsync(dir);
    ::close(dir);
  }
  return true;
}

namespace {

struct ConfigWriter {
  struct Job {
    std::function<void()> work;
    std::chrono::steady_clock::time_point notBefore;
  };
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> jobs;
  bool quit = false;
  std::thread worker{[this] {
    while (true) {
      std::function<void()> job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait(lock, [&] { return quit || !jobs.empty(); });
        if (jobs.empty()) return;
        while (!quit && std::chrono::steady_clock::now() < jobs.front().notBefore)
          wake.wait_until(lock, jobs.front().notBefore);
        job = std::move(jobs.front().work);
        jobs.pop_front();
      }
      job();
    }
  }};
  ~ConfigWriter() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      quit = true;
    }
    wake.notify_one();
    worker.join();
  }
};

ConfigWriter& configWriter() {
  static ConfigWriter writer;
  return writer;
}

}  // namespace

void queueConfigWork(std::function<void()> work, std::chrono::steady_clock::time_point notBefore) {
  ConfigWriter& writer = configWriter();
  {
    std::lock_guard<std::mutex> lock(writer.mutex);
    writer.jobs.push_back({std::move(work), notBefore});
  }
  writer.wake.notify_one();
}

bool drainConfigWork(double seconds) {
  auto done = std::make_shared<std::promise<void>>();
  auto finished = done->get_future();
  ConfigWriter& writer = configWriter();
  {
    std::lock_guard<std::mutex> lock(writer.mutex);
    for (ConfigWriter::Job& job : writer.jobs) job.notBefore = {};
    writer.jobs.push_back({[done] { done->set_value(); }, {}});
  }
  writer.wake.notify_one();
  return finished.wait_for(std::chrono::duration<double>(seconds)) == std::future_status::ready;
}
