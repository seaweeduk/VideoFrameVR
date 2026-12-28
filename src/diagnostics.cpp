// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "diagnostics.h"
#include "menu_command.h"

#include "media_server.h"
#include "platform.h"
#include "run_log.h"
#include "app_dirs.h"
#include "settings.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string_view>
#include <system_error>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string readFile(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// The Downloads folder: XDG's user-dirs.dirs, else ~/Downloads.
fs::path downloadDir() {
  const char* homeEnv = std::getenv("HOME");
  const std::string home = homeEnv ? homeEnv : ".";
  std::ifstream dirs(configDir().parent_path() / "user-dirs.dirs");
  for (std::string line; std::getline(dirs, line);) {
    if (line.rfind("XDG_DOWNLOAD_DIR=", 0) != 0) continue;
    std::string value = line.substr(17);
    if (value.size() >= 2 && value.front() == '"') value = value.substr(1, value.size() - 2);
    if (value.rfind("$HOME", 0) == 0) value = home + value.substr(5);
    if (!value.empty() && value[0] == '/' && value != home) return value;
  }
  return fs::path(home) / "Downloads";
}

// settings.conf without what could identify someone: folders, addresses and
// keys, nor the app lock's PIN and what it hides.
std::string anonymisedSettings(const std::string& text) {
  std::istringstream in(text);
  std::string out;
  for (std::string line; std::getline(in, line);) {
    const size_t eq = line.find('=');
    if (eq != std::string::npos && eq + 1 < line.size()) {
      const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
      bool secret = value.find('/') != std::string::npos || key == "app_lock_pin" || key == "app_lock_source";
      for (const char* word : {"key", "url", "path", "folder", "password", "user", "host", "share", "address"})
        secret = secret || key.find(word) != std::string::npos;
      if (secret) line = key + "=<removed>";
    }
    out += line + "\n";
  }
  return anonymised(out);
}

// A zip of stored (uncompressed) files: no compression library needed, and
// every system opens it.
class Zip {
 public:
  void add(const std::string& name, const std::string& data, std::time_t when) {
    std::tm t{};
    localtime_r(&when, &t);
    Entry e;
    e.name = name;
    e.crc = crc32(data);
    e.size = static_cast<uint32_t>(data.size());
    e.time = static_cast<uint16_t>(t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec / 2);
    e.date = static_cast<uint16_t>(std::max(0, t.tm_year - 80) << 9 | (t.tm_mon + 1) << 5 | t.tm_mday);
    e.offset = static_cast<uint32_t>(out_.size());
    u32(0x04034b50);
    common(e);
    out_ += name;
    out_ += data;
    entries_.push_back(e);
  }

  std::string finish() {
    const uint32_t start = static_cast<uint32_t>(out_.size());
    for (const Entry& e : entries_) {
      u32(0x02014b50);
      u16(0x031e);  // made on Unix, zip 3.0
      common(e);
      u16(0);  // comment
      u16(0);  // disk
      u16(0);  // internal attributes
      u32(0100644u << 16);
      u32(e.offset);
      out_ += e.name;
    }
    const uint32_t size = static_cast<uint32_t>(out_.size()) - start;
    u32(0x06054b50);
    u16(0);
    u16(0);
    u16(static_cast<uint16_t>(entries_.size()));
    u16(static_cast<uint16_t>(entries_.size()));
    u32(size);
    u32(start);
    u16(0);
    return std::move(out_);
  }

 private:
  struct Entry {
    std::string name;
    uint32_t crc = 0, size = 0, offset = 0;
    uint16_t time = 0, date = 0;
  };

  void u16(uint16_t v) {
    out_ += static_cast<char>(v & 0xff);
    out_ += static_cast<char>(v >> 8);
  }
  void u32(uint32_t v) {
    u16(static_cast<uint16_t>(v & 0xffff));
    u16(static_cast<uint16_t>(v >> 16));
  }
  // What the local and central headers share, from "version needed" on.
  void common(const Entry& e) {
    u16(20);
    u16(0x0800);  // UTF-8 names
    u16(0);       // stored
    u16(e.time);
    u16(e.date);
    u32(e.crc);
    u32(e.size);
    u32(e.size);
    u16(static_cast<uint16_t>(e.name.size()));
    u16(0);  // extra
  }

  static uint32_t crc32(const std::string& data) {
    static const std::vector<uint32_t> table = [] {
      std::vector<uint32_t> t(256);
      for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        t[i] = c;
      }
      return t;
    }();
    uint32_t c = 0xffffffffu;
    for (const unsigned char b : data) c = table[(c ^ b) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
  }

  std::string out_;
  std::vector<Entry> entries_;
};

void hideServers(const Settings& settings) {
  // Logs from before the media server was hidden still name it.
  hideInRunLog(urlHost(settings.stash.url), kHiddenServer);
  for (const StashSettings& other : settings.otherServers)
    hideInRunLog(urlHost(other.url), kHiddenServer);
}

struct File {
  explicit File(int fd) : fd(fd) {}
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  ~File() { if (fd >= 0) close(fd); }
  int fd;
};

constexpr int kDirectory = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
constexpr int kFile = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;

// Uninstall can leave the child profile behind. Check the bundled binary
// or the installer's selected release, without starting the child.
bool relayInstalled(int app) {
  struct stat st{};
  if (!fstatat(app, "relay-removed", &st, AT_SYMLINK_NOFOLLOW) || errno != ENOENT) return false;
  std::error_code ec;
  const auto player = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && player.is_absolute() &&
      fs::is_regular_file(fs::symlink_status(player.parent_path() / "relay-headless", ec))) return true;

  const File releases(openat(app, "relay-releases", kDirectory));
  const File selection(openat(releases.fd, "selection.json", kFile));
  char bytes[512];
  if (selection.fd < 0 || fstat(selection.fd, &st) || !S_ISREG(st.st_mode) ||
      st.st_size <= 0 || static_cast<size_t>(st.st_size) >= sizeof bytes ||
      read(selection.fd, bytes, sizeof bytes) != st.st_size)
    return false;
  const auto selected = nlohmann::json::parse(bytes, bytes + st.st_size, nullptr, false);
  for (const char* key : {"current", "next"}) {
    if (!selected.contains(key) || !selected[key].is_string()) continue;
    const auto version = selected[key].get<std::string>();
    if (version.empty() || version.front() == '.' || version.find_first_not_of("0123456789.") != std::string::npos)
      continue;
    const File slot(openat(releases.fd, version.c_str(), kDirectory));
    if (slot.fd >= 0 && !fstatat(slot.fd, "relay-headless", &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode))
      return true;
  }
  return false;
}

// The dialog checks availability only. The worker rechecks each file and
// reads only Relay's dedicated logs, oldest first, never its other data.
bool relayLogs(std::string* text) {
  if (!kStandaloneHeadset) return false;
  const auto dir = dataDir();
  if (!dir.is_absolute()) return false;
  const File app(open(dir.c_str(), kDirectory));
  if (app.fd < 0 || !relayInstalled(app.fd)) return false;
  const File profile(openat(app.fd, "local-relay", kDirectory));
  const File data(openat(profile.fd, "data", kDirectory));
  const File logs(openat(data.fd, "logs", kDirectory));
  if (logs.fd < 0) return false;
  for (const char* name : {"relay.3.log", "relay.2.log", "relay.1.log", "relay.log"}) {
    const File file(openat(logs.fd, name, kFile));
    struct stat st{};
    if (file.fd < 0 || fstat(file.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        st.st_nlink != 1 || st.st_size <= 0 || st.st_size > 256 * 1024) continue;
    if (!text) return true;
    std::string part(static_cast<size_t>(st.st_size), '\0');
    if (read(file.fd, part.data(), part.size()) != st.st_size) continue;
    if (!text->empty() && text->back() != '\n') *text += '\n';
    *text += part;
  }
  return text && !text->empty();
}

}  // namespace

bool hasRelayLogs() { return relayLogs(nullptr); }

std::string saveDiagnostics(std::string& error, bool includeRelay) {
  hideServers(loadSettings());

  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  char stamp[32];
  std::strftime(stamp, sizeof(stamp), "%Y-%m-%d-%H%M%S", &local);

  Zip zip;
  zip.add("README.txt",
          std::string(kAppTitle) + " " + VIDEOFRAMEVR_VERSION + " diagnostics, saved " + stamp +
              ".\n\n"
              "logs/          the last runs' logs, newest last\n"
              "settings.conf  the settings\n\n"
              "The app redacts known paths and server names. Check the contents before\n"
              "sharing, especially messages from other software or servers.\n",
          now);
  std::error_code ec;
  std::string settingsText = readFile(configDir() / "settings.conf");
  if (!settingsText.empty()) zip.add("settings.conf", anonymisedSettings(settingsText), now);
  std::vector<fs::path> logs;
  for (fs::directory_iterator it(runLogDir(), ec), end; !ec && it != end; it.increment(ec))
    if (it->path().extension() == ".log" && it->path().filename() != "relay.log") logs.push_back(it->path());
  std::sort(logs.begin(), logs.end());
  for (const fs::path& log : logs) {
    const auto written = fs::last_write_time(log, ec);
    const std::time_t when =
        ec ? now
           : std::chrono::system_clock::to_time_t(
                 std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                     written - fs::file_time_type::clock::now() + std::chrono::system_clock::now()));
    zip.add("logs/" + log.filename().string(), anonymised(readFile(log)), when);
  }
  std::string relay;
  if (includeRelay && relayLogs(&relay)) zip.add("logs/relay.log", anonymised(relay), now);

  const fs::path dir = downloadDir();
  fs::create_directories(dir, ec);
  const fs::path path = dir / (std::string(kAppName) + "-diagnostics-" + stamp + ".zip");
  const fs::path part = path.string() + ".part";
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    const std::string data = zip.finish();
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) {
      fs::remove(part, ec);
      error = "could not write to " + dir.string();
      return {};
    }
  }
  fs::rename(part, path, ec);
  if (ec) {
    fs::remove(part, ec);
    error = "could not write to " + dir.string();
    return {};
  }
  return path.string();
}

DiagnosticsExport::~DiagnosticsExport() {
  stopping_ = true;
  if (worker_.joinable()) worker_.join();
}

DiagnosticsExport::Finished DiagnosticsExport::save(bool includeRelay) {
  std::string error;
  const std::string path = saveDiagnostics(error, includeRelay);
  if (path.empty()) std::fprintf(stderr, "Diagnostics: %s\n", error.c_str());
  else std::printf("Diagnostics saved: %s\n", path.c_str());
  return {path.empty() ? State::Failed : State::Saved, fs::path(path).filename().string()};
}

static bool runLogName(const std::string& name) {
  constexpr std::string_view pattern = "0000-00-00_00-00-00-000000.log";
  if (name.size() != pattern.size()) return false;
  for (size_t i = 0; i < name.size(); ++i) {
    if (pattern[i] == '0' ? name[i] < '0' || name[i] > '9' : name[i] != pattern[i]) return false;
  }
  return true;
}

// Allow only timestamped player logs, selected playback settings and the
// disclosed local Relay logs.
// Adding a file to the local export must never opt it into uploads.
DiagnosticsExport::Finished DiagnosticsExport::send(const Settings& settings, bool includeRelay) {
  hideServers(settings);
  const auto now = std::time(nullptr);
  Zip zip;
  zip.add("README.txt", std::string(kAppTitle) + " " + VIDEOFRAMEVR_VERSION +
                            "\nRecent run logs and playback settings.\n", now);
  zip.add("settings.conf", settingLines(settings, {
      "performance_preset", "video_resolution", "video_resolution_pixels", "refresh_rate",
      "foveation", "sharp_bins", "foveation_ring", "foveation_outside", "frame_reuse",
      "video_mipmaps", "anti_shimmer", "sharpen", "tone_look", "seek_preview", "seek_preview_3d",
      "environment", "playback_environment", "tv_gamma", "spatial_audio", "audio_offset_ms",
      "screen_distance_cm", "screen_height_cm", "screen_elevation_cm", "screen_curve",
  }), now);

  std::error_code ec;
  std::vector<fs::path> logs;
  for (fs::directory_iterator it(runLogDir(), ec), end; !ec && it != end; it.increment(ec)) {
    const auto name = it->path().filename().string();
    if (runLogName(name) && fs::is_regular_file(it->symlink_status(ec)))
      logs.push_back(it->path());
  }
  if (ec || logs.empty()) return {State::SendFailed, {}};
  std::sort(logs.begin(), logs.end());
  if (logs.size() > 10) logs.erase(logs.begin(), logs.end() - 10);
  size_t remaining = 16 * 1024 * 1024;
  for (const auto& log : logs) {
    if (stopping_) return {State::SendFailed, {}};
    const int fd = ::open(log.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {State::SendFailed, {}};
    const auto closeFile = [](FILE* file) { std::fclose(file); };
    std::unique_ptr<FILE, decltype(closeFile)> in(fdopen(fd, "r"), closeFile);
    if (!in) {
      ::close(fd);
      return {State::SendFailed, {}};
    }
    struct stat info{};
    if (fstat(fd, &info) || !S_ISREG(info.st_mode)) return {State::SendFailed, {}};
    if (static_cast<size_t>(info.st_size) > remaining) return {State::TooLarge, {}};
    std::string data(static_cast<size_t>(info.st_size), '\0');
    if (std::fread(data.data(), 1, data.size(), in.get()) != data.size()) return {State::SendFailed, {}};
    const auto clean = anonymised(data);
    const size_t used = std::max(data.size(), clean.size());
    if (used > remaining) return {State::TooLarge, {}};
    remaining -= used;
    zip.add("logs/" + log.filename().string(), clean, now);
  }
  std::string relay, withRelay;
  if (includeRelay && relayLogs(&relay) && relay.size() <= remaining) {
    const auto clean = anonymised(relay);
    if (clean.size() <= remaining) {
      Zip extended = zip;
      extended.add("logs/relay.log", clean, now);
      withRelay = extended.finish();
    }
  }
  return upload(zip.finish(), withRelay);
}

bool DiagnosticsExport::handle(const MenuCommand& command, const Settings& settings) {
  if (command.type != MenuCommand::SaveDiagnostics && command.type != MenuCommand::SendDiagnostics)
    return false;
  if (state_ == State::Saving || state_ == State::Sending) return true;
  if (worker_.joinable()) worker_.join();
  const bool sending = command.type == MenuCommand::SendDiagnostics;
  state_ = sending ? State::Sending : State::Saving;
  result_.clear();
  finished_.reset();
  worker_ = std::thread([this, sending, settings, includeRelay = command.option == 1] {
    Finished result{sending ? State::SendFailed : State::Failed, {}};
    try {
      result = sending ? send(settings, includeRelay) : save(includeRelay);
    } catch (const std::exception&) {
      std::fprintf(stderr, "Diagnostics: could not prepare report\n");
    }
    std::lock_guard<std::mutex> lock(lock_);
    finished_ = std::move(result);
  });
  return true;
}

void DiagnosticsExport::poll() {
  if (state_ != State::Saving && state_ != State::Sending) return;
  std::lock_guard<std::mutex> lock(lock_);
  if (!finished_) return;
  state_ = finished_->state;
  result_ = std::move(finished_->result);
}
