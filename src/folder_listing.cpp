// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "folder_listing.h"

#include "file_util.h"
#include "location.h"
#include "stash_text.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <thread>

#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {

// Folded without accents, with ASCII punctuation as spaces, so "cafe"
// finds "Paris_Café" and "new york" finds "New-York".
std::string searchable(const std::string& text) {
  std::string s = searchFold(text);
  for (char& c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x80 && !std::isalnum(u)) c = ' ';
  }
  return s;
}

// Files without their extension: "mp4" is not part of what you look for.
std::string searchNameOf(const FolderListing::Entry& entry) {
  return searchable(entry.directory ? entry.name : fs::path(entry.name).stem().string());
}

// What read() finds, in order.
std::vector<FolderListing::Entry> listFolder(const std::string& dir, FolderListing::Kind kind,
                                            FolderListing::Order order, remote::Status& status,
                                            const std::vector<std::string>& extensions) {
  using Entry = FolderListing::Entry;
  using Order = FolderListing::Order;
  const bool subtitles = kind == FolderListing::Kind::Subtitle;
  const bool importing = kind == FolderListing::Kind::Import;
  if (importing && (!fs::path(dir).is_absolute() || remote::isRemote(dir))) {
    status = remote::Status::Offline;
    return {};
  }
  std::vector<Entry> entries;
  std::error_code ec;
  const bool byDate = order == Order::Newest || order == Order::Oldest;
  auto modified = [](const fs::directory_entry& item) -> int64_t {
    struct stat st;
    return ::stat(item.path().c_str(), &st) == 0 ? static_cast<int64_t>(st.st_mtime) : 0;
  };
  if (remote::isRemote(dir)) {
    std::vector<remote::Entry> remote;
    status = remote::list(dir, remote);
    if (status != remote::Status::Ok) return {};
    for (const auto& item : remote) {
      if (item.name.empty() || (!item.folder && macSidecar(item.name))) continue;
      if (item.folder || (subtitles ? isSubtitleFile(item.name)
                                    : isVideoFile(item.name) || isPhotoFile(item.name) ||
                                          isListedPartial(dir + "/" + item.name))) {
        entries.push_back({item.name, dir + "/" + item.name, item.folder, item.modified, item.size});
        entries.back().hidden = item.hidden || (!item.folder && dotName(item.name));
      }
    }
  } else for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const auto& item = *it;
    const std::string name = item.path().filename().string();
    if (name.empty()) continue;
    std::error_code typeError;
    const bool directory = item.is_directory(typeError);
    if (!directory && macSidecar(name)) continue;
    if (directory) {
      Entry entry{name, item.path().string(), true};
      // A folder is as new as the newest thing in it (its own date if empty),
      // so one that just got a video comes first.
      if (byDate) {
        std::error_code listError;
        for (fs::directory_iterator inside(item.path(), listError), end;
             !listError && inside != end; inside.increment(listError))
          entry.modified = std::max(entry.modified, modified(*inside));
        if (entry.modified == 0) entry.modified = modified(item);
      }
      if (item.is_symlink(typeError)) entry.target = withoutLinks(entry.path);
      entries.push_back(std::move(entry));
    } else {
      if (importing) {
        const std::string ext = foldFileName(item.path().extension().string());
        if (std::find(extensions.begin(), extensions.end(), ext) == extensions.end() ||
            !fs::is_regular_file(item.symlink_status(typeError))) continue;
      } else if (subtitles ? !isSubtitleFile(item.path()) :
                 !isVideoFile(item.path()) && !isPhotoFile(item.path()) && !isListedPartial(item.path())) {
        continue;
      }
      Entry entry{name, item.path().string(), false};
      entry.hidden = dotName(name);
      if (byDate) {
        entry.modified = modified(item);
      } else if (order == Order::Largest || order == Order::Smallest) {
        std::error_code sizeError;
        const auto size = item.file_size(sizeError);
        if (!sizeError) entry.size = size;
      }
      entries.push_back(std::move(entry));
    }
  }
  if (ec) {
    status = ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory
        ? remote::Status::Missing : remote::Status::Offline;
    return {};
  }
  status = remote::Status::Ok;
  for (Entry& entry : entries) {
    entry.nameKey = fileNameSortKey(foldFileName(entry.name));
    entry.searchName = searchNameOf(entry);
  }
  // Folders first, then the files, each in the chosen order (folders by
  // name when sorting by size).
  std::sort(entries.begin(), entries.end(), [order](const Entry& a, const Entry& b) {
    if (a.directory != b.directory) return a.directory;
    switch (order) {
      case Order::NameDown: return b.nameKey < a.nameKey;
      case Order::Newest:
        if (a.modified != b.modified) return a.modified > b.modified;
        break;
      case Order::Oldest:
        if (a.modified != b.modified) return a.modified < b.modified;
        break;
      case Order::Largest:
        if (!a.directory && a.size != b.size) return a.size > b.size;
        break;
      case Order::Smallest:
        if (!a.directory && a.size != b.size) return a.size < b.size;
        break;
      default: break;
    }
    return a.nameKey < b.nameKey;
  });
  return entries;
}

// The files' dates and sizes not read for the order: one stat each.
void addDetails(std::vector<FolderListing::Entry>& entries) {
  for (FolderListing::Entry& e : entries) {
    if (e.directory || remote::isRemote(e.path) || (e.modified && e.size)) continue;
    struct stat st;
    if (::stat(e.path.c_str(), &st) != 0) continue;
    e.modified = st.st_mtime;
    e.size = static_cast<uint64_t>(st.st_size);
  }
}

}  // namespace

struct FolderListing::Pending {
  std::mutex mutex;
  const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
  // How far the thread is: the entries are there, then the same with the
  // files' dates and sizes.
  enum class Progress { Listing, Listed, Detailed };
  Progress progress = Progress::Listing;
  bool unavailable = false;
  remote::Status status = remote::Status::Ok;
  std::string directory, target;
  std::vector<Entry> entries;
  std::vector<Entry> details;
};

void FolderListing::read(const std::string& dir, Kind kind, Order order,
                         const std::vector<std::string>& fallbacks, const std::vector<std::string>& extensions) {
  if (dir != directory_) {
    entries_.clear();
    target_.clear();
  }
  directory_ = dir;
  // On its own thread, which keeps running if the browser moves on (a newer
  // read replaces this one; the old result is dropped).
  auto job = std::make_shared<Pending>();
  pending_ = job;
  stage_ = Stage::Reading;
  std::thread([job, dir, kind, order, fallbacks, extensions] {
    std::string folder = dir;
    remote::Status status = remote::Status::Ok;
    size_t fallback = 0;
    std::vector<Entry> entries;
    while (!folder.empty()) {
      entries = listFolder(folder, kind, order, status, extensions);
      if (status != remote::Status::Missing) break;
      if (fallback < fallbacks.size()) {
        folder = fallbacks[fallback++];
        continue;
      }
      const std::string parent = parentFolder(folder);
      if (parent == folder || parent.empty()) break;
      folder = parent;
    }
    std::vector<Entry> details = entries;
    std::string target = withoutLinks(folder);
    {
      std::lock_guard<std::mutex> lock(job->mutex);
      job->directory = folder;
      job->target = std::move(target);
      job->entries = std::move(entries);
      job->unavailable = status != remote::Status::Ok;
      job->status = remote::isRemote(folder) ? status : remote::Status::Ok;
      job->progress = Pending::Progress::Listed;
    }
    addDetails(details);
    std::lock_guard<std::mutex> lock(job->mutex);
    job->details = std::move(details);
    job->progress = Pending::Progress::Detailed;
  }).detach();
}

bool FolderListing::poll() {
  if (stage_ == Stage::Complete) return false;
  const std::shared_ptr<Pending> job = pending_;  // alive until unlocked
  {
    std::lock_guard<std::mutex> lock(job->mutex);
    if (job->progress == Pending::Progress::Listing) {
      if (stage_ != Stage::Reading ||
          std::chrono::steady_clock::now() - job->started < std::chrono::seconds(10))
        return false;
      entries_.clear();
      stage_ = Stage::TimedOut;
      // A late successful read can still recover this folder, unless we move on.
      return true;
    }
    if (stage_ != Stage::Listed) {
      directory_ = job->directory;
      target_ = job->target;
      entries_ = std::move(job->entries);
      stage_ = Stage::Listed;
      unavailable_ = job->unavailable;
      status_ = job->status;
      if (job->progress != Pending::Progress::Detailed) return true;
    }
    if (job->progress != Pending::Progress::Detailed) return false;
    entries_ = std::move(job->details);  // the same entries in the same order
  }
  pending_.reset();
  stage_ = Stage::Complete;
  return true;
}

bool FolderListing::unavailable() const {
  switch (stage_) {
    case Stage::Reading: return false;
    case Stage::TimedOut: return true;
    case Stage::Listed:
    case Stage::Complete: return unavailable_;
  }
  return unavailable_;
}

remote::Status FolderListing::status() const {
  switch (stage_) {
    case Stage::Reading: return remote::Status::Ok;
    case Stage::TimedOut: return remote::isRemote(directory_) ? remote::Status::Offline : remote::Status::Ok;
    case Stage::Listed:
    case Stage::Complete: return status_;
  }
  return status_;
}

void FolderListing::arrange(const std::vector<size_t>& order) {
  if (order.size() != entries_.size()) return;
  std::vector<Entry> arranged;
  arranged.reserve(order.size());
  for (const size_t i : order) arranged.push_back(std::move(entries_[i]));
  entries_ = std::move(arranged);
}

bool FolderListing::matches(const Entry& entry, const std::string& query) {
  if (query.empty()) return true;
  const std::string haystack = entry.searchName.empty() ? searchNameOf(entry) : entry.searchName;
  // Every name of a list is asked for the same words.
  thread_local std::string asked, words;
  if (asked != query) {
    asked = query;
    words = searchable(query);
  }
  size_t start = 0;
  while ((start = words.find_first_not_of(' ', start)) != std::string::npos) {
    const size_t end = std::min(words.find(' ', start), words.size());
    if (haystack.find(words.substr(start, end - start)) == std::string::npos) return false;
    start = end;
  }
  return true;
}
