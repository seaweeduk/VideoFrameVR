// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_install.h"

#include "app_dirs.h"
#include "deovr_json.h"
#include "file_util.h"
#include "platform.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>

namespace relay {
namespace fs = std::filesystem;
namespace {
constexpr size_t kMiB = 1024 * 1024;
constexpr size_t kTools = 350 * kMiB;

fs::path removedFile() { return dataDir() / "relay-removed"; }

// The child holds this lock for the lifetime of its store. Never erase a
// profile another process still has open, even after our own child exited.
bool eraseProfile() {
  const fs::path root = dataDir() / "local-relay";
  std::error_code ec;
  if (!fs::exists(root, ec)) return !ec;
  if (!fs::is_directory(fs::symlink_status(root, ec))) return false;
  const int fd = open((root / "data/lock").c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0 && errno != ENOENT) return false;
  if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) {
    close(fd);
    return false;
  }
  fs::remove_all(root, ec);
  if (fd >= 0) close(fd);
  return !ec;
}
}

RelayInstall::RelayInstall() {
  initialize();
  if (!status_.bundled) return;
  std::error_code ec;
  if (fs::exists(removedFile(), ec) || ec) status_.phase = Phase::Removed;
}

void RelayInstall::initialize() {
  if (!kStandaloneHeadset || !RelayRelease::pinned()) return;
  directory_ = dataDir() / "relay-releases";
  status_.phase = Phase::Idle;
  std::error_code ec;
  if (fs::exists(directory_, ec) && openDirectory()) load();
}

bool RelayInstall::beginRemoval() {
  if (!kStandaloneHeadset || busy() || status_.phase == Phase::Removing ||
      (!status_.active() && status_.phase != Phase::RemovalFailed && status_.phase != Phase::Storage)) return false;
  status_.phase = Phase::Removing;
  return true;
}

void RelayInstall::finishRemoval() {
  if (status_.phase != Phase::Removing) return;
  const auto releases = dataDir() / "relay-releases";
  if (directory_.empty()) directory_ = releases;
  if (!openDirectory() || (status_.bundled && !replaceFile(removedFile(), "removed\n", true)) ||
      !eraseProfile()) {
    status_.phase = Phase::RemovalFailed;
    return;
  }
  std::error_code ec;
  fs::remove_all(releases, ec);
  close(std::exchange(lock_, -1));
  if (status_.bundled) directory_.clear();
  if (ec) {
    status_.phase = Phase::RemovalFailed;
    return;
  }
  current_.clear();
  next_.clear();
  launch_ = Launch::Normal;
  offer_ = {};
  if (status_.bundled) status_.phase = Phase::Removed;
  else {
    status_ = {};
    status_.phase = Phase::Idle;
  }
}

bool RelayInstall::activate() {
  if (status_.bundled && status_.phase == Phase::Removed) {
    std::error_code ec;
    fs::remove(removedFile(), ec);
    if (ec) {
      status_.phase = Phase::RemovalFailed;
      return false;
    }
    status_.phase = Phase::Idle;
  }
  return status_.active();
}

RelayInstall::~RelayInstall() {
  if (busy()) {
    transfer_.cancel = true;
    job_.wait();
    if (status_.phase != Phase::Checking) discard(offer_.version);
  }
  if (lock_ >= 0) close(lock_);
}

bool RelayInstall::openDirectory() {
  if (lock_ >= 0) return true;
  status_.phase = Phase::Storage;
  if (!directory_.is_absolute()) return false;
  std::error_code ec;
  fs::create_directories(directory_.parent_path(), ec);
  if (ec || (mkdir(directory_.c_str(), 0700) && errno != EEXIST)) return false;
  const int fd = open(directory_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return false;
  struct stat st{};
  if (fstat(fd, &st) || st.st_uid != geteuid() || fchmod(fd, 0700)) {
    close(fd);
    return false;
  }
  if (flock(fd, LOCK_EX | LOCK_NB)) {
    close(fd);
    status_.phase = Phase::Busy;
    return false;
  }
  lock_ = fd;
  status_.phase = Phase::Idle;
  return true;
}

void RelayInstall::load() {
  std::error_code ec;
  const auto file = directory_ / "selection.json";
  if (!fs::exists(file, ec) && !ec) return;
  std::ifstream in(file);
  char data[512];
  in.read(data, sizeof data);
  const auto j = deovr::parse({data, static_cast<size_t>(in.gcount())}, 2);
  const auto current = deovr::text(j, "current"), next = deovr::text(j, "next");
  if (!in.eof() || !j.contains("current") || !j["current"].is_string() ||
      !j.contains("next") || !j["next"].is_string() ||
      (!current.empty() && !RelayRelease::validVersion(current)) ||
      (!next.empty() && !RelayRelease::validVersion(next, current))) {
    status_.phase = Phase::Storage;
    return;
  }
  current_ = current;
  next_ = next;
  status_.installed = next_.empty() ? current_ : next_;
  status_.phase = next.empty() ? Phase::Idle : Phase::Staged;
}

bool RelayInstall::select(const std::string& current, const std::string& next) {
  const nlohmann::json j{{"current", current}, {"next", next}};
  if (!replaceFile(directory_ / "selection.json", j.dump(), true)) {
    status_.phase = Phase::Storage;
    return false;
  }
  current_ = current;
  next_ = next;
  status_.installed = next_.empty() ? current_ : next_;
  return true;
}

void RelayInstall::discard(const std::string& version) {
  if (version.empty() || version == current_ || version == next_) return;
  std::error_code ec;
  fs::remove_all(directory_ / version, ec);
}

bool RelayInstall::busy() const {
  return status_.phase == Phase::Checking || status_.phase == Phase::Downloading ||
         status_.phase == Phase::Verifying;
}

void RelayInstall::request(Request request) {
  if (directory_.empty() || status_.bundled || status_.phase == Phase::Removing ||
      status_.phase == Phase::RemovalFailed) return;
  if (request == Request::Cancel) {
    if (busy()) transfer_.cancel = true;
    else if (status_.phase == Phase::Offer) status_.phase = Phase::Idle;
    return;
  }
  if (busy()) return;
  if (!next_.empty()) {
    if (status_.phase == Phase::Storage && launch_ == Launch::Trial) connected();
    return;
  }
  transfer_.cancel = false;
  transfer_.percent = 0;
  try {
    if (request == Request::Check) {
      if (lock_ < 0 || status_.phase == Phase::Storage) {
        if (!openDirectory()) return;
        status_.phase = Phase::Idle;
        load();
        if (status_.phase != Phase::Idle) return;
      }
      offer_ = {};
      job_ = std::async(std::launch::async, [this, current = current_] { return offer_.check(current, transfer_); });
      status_.phase = Phase::Checking;
    } else if (status_.phase == Phase::Offer) {
      discard(offer_.version);  // including a partial slot after an interrupted write
      const auto slot = directory_ / offer_.version;
      std::error_code ec;
      const auto space = fs::space(directory_, ec);
      const auto required = offer_.bytes + (current_.empty() ? kTools : 0);
      if (ec || space.available < required || mkdir(slot.c_str(), 0700)) {
        status_.phase = Phase::Storage;
        return;
      }
      job_ = std::async(std::launch::async, [this, slot] { return offer_.stage(slot, transfer_); });
      status_.phase = Phase::Downloading;
      status_.percent = 0;
    }
  } catch (const std::system_error&) {
    status_.phase = Phase::Storage;
  }
}

void RelayInstall::update() {
  if (!busy()) return;
  if (job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    Phase result = Phase::Storage;
    try {
      result = job_.get();
    } catch (const std::exception&) {
      // A transfer that couldn't finish must never select its partial slot.
    }
    finish(transfer_.cancel ? Phase::Idle : result);
  } else if (status_.phase == Phase::Downloading) {
    status_.percent = transfer_.percent;
    if (status_.percent == 100) status_.phase = Phase::Verifying;
  }
}

void RelayInstall::finish(Phase result) {
  const bool writing = status_.phase != Phase::Checking;
  status_.phase = result;
  if (result == Phase::Offer) {
    status_.version = offer_.version;
    status_.mib = (offer_.bytes + kMiB - 1) / kMiB;
  } else if (writing) {
    if (result == Phase::Staged && select(current_, offer_.version)) return;
    discard(offer_.version);
  }
}

fs::path RelayInstall::prepare() {
  if (!status_.active()) return {};
  if (status_.installed.empty()) return {};
  launch_ = next_.empty() ? Launch::Normal : Launch::Trial;
  const auto slot = directory_ / status_.installed;
  if (!RelayRelease::verified(slot)) return {};
  return slot / "relay-headless";
}

void RelayInstall::connected() {
  if (launch_ != Launch::Trial) return;
  const auto old = current_;
  if (!select(next_, {})) return;
  launch_ = Launch::Normal;
  status_.phase = Phase::Idle;
  discard(old);
}

bool RelayInstall::rollback() {
  if (launch_ != Launch::Trial) return false;
  launch_ = Launch::Normal;
  const auto failed = next_;
  if (!select(current_, {})) {
    // Keep the good slot usable even if the disk filled up during startup.
    next_.clear();
    status_.installed = current_;
    discard(failed);
    if (!select(current_, {})) return !current_.empty();
  }
  discard(failed);
  status_.phase = current_.empty() ? Phase::Invalid : Phase::Restored;
  return !current_.empty();
}

}  // namespace relay
