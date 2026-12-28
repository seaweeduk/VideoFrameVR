// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "settings.h"

#include "app_dirs.h"
#include "controls.h"
#include "eye_resolution.h"
#include "file_util.h"
#include "platform.h"
#include "presets.h"
#include "refresh_rate.h"
#include "skip_mode.h"
#include "value_ranges.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path settingsPath() { return configDir() / "settings.conf"; }

// The file keeps only what differs from the defaults, so a default that
// changes (or differs on the Frame) reaches everyone who left it alone. Older
// files have every key; this line tells the two apart.
constexpr const char* kFormatLine = "settings_version=2";

// Stereo focus keys are kept from older files whatever their value: whether
// one is missing changes how the others read (FocusSettingsReader).
bool focusKey(const std::string& key) {
  return key.rfind("focus", 0) == 0 || key.rfind("user_ipd", 0) == 0 ||
         key == "camera_baseline_mm";
}

using Entries = std::vector<std::pair<std::string, std::string>>;

Entries entries(std::istream& in) {
  Entries out;
  std::string line;
  while (std::getline(in, line)) {
    const size_t eq = line.find('=');
    if (eq != std::string::npos) out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
  }
  return out;
}

// settings_list.h's codecs: how a plain setting's value follows its key, and
// how it is read back.

// A switch written 1 or 0: only "1" reads as on, or all but "0" does. Which
// one decides what a damaged value reads as.
struct TrueIfOne {
  void write(std::ostream& out, bool on) const { out << (on ? 1 : 0); }
  void read(const std::string& value, bool& on) const { on = value == "1"; }
};
struct FalseIfZero {
  void write(std::ostream& out, bool on) const { out << (on ? 1 : 0); }
  void read(const std::string& value, bool& on) const { on = value != "0"; }
};

struct Text {
  void write(std::ostream& out, const std::string& text) const { out << text; }
  void read(const std::string& value, std::string& text) const { text = value; }
};

// A whole number kept within its range (not a number: 0, then the range).
struct Clamped {
  ValueRange range;
  void write(std::ostream& out, int n) const { out << n; }
  void read(const std::string& value, int& n) const {
    n = std::clamp(std::atoi(value.c_str()), range.least, range.most);
  }
};

// Seconds on one of its range's steps.
struct Snapped {
  SkipRange range;
  void write(std::ostream& out, int seconds) const { out << seconds; }
  void read(const std::string& value, int& seconds) const { seconds = range.snap(std::atof(value.c_str())); }
};

// An enum by its name; an unknown name keeps the value read before it.
struct ByName {
  void write(std::ostream& out, RelayUpdates updates) const {
    out << (updates == RelayUpdates::Automatic ? "automatic" : updates == RelayUpdates::Manual ? "manual" : "unasked");
  }
  void read(const std::string& value, RelayUpdates& updates) const {
    if (value == "automatic") updates = RelayUpdates::Automatic;
    if (value == "manual") updates = RelayUpdates::Manual;
  }
  void write(std::ostream& out, SkipMode mode) const { out << skipModeName(mode); }
  void read(const std::string& value, SkipMode& mode) const { parseSkipMode(value, mode); }
  void write(std::ostream& out, AntiShimmer a) const { out << antiShimmerName(a); }
  void read(const std::string& value, AntiShimmer& a) const { parseAntiShimmer(value, a); }
  void write(std::ostream& out, Environment e) const { out << environmentName(e); }
  void read(const std::string& value, Environment& e) const { parseEnvironment(value, e); }
  void write(std::ostream& out, std::optional<Environment> e) const {
    out << (e ? environmentName(*e) : "same");
  }
  void read(const std::string& value, std::optional<Environment>& e) const {
    Environment chosen;
    if (value == "same") e.reset();
    else if (parseEnvironment(value, chosen)) e = chosen;
  }
};

template <class Codec, class T>
void writeLine(std::ostream& out, const char* key, const Codec& codec, const T& value) {
  out << key << "=";
  codec.write(out, value);
  out << "\n";
}

// The lines settings_list.h leaves to settings.cpp, at their places in it.
void accentLines(std::ostream& out, const Settings& s) {
  out << "accent=" << accentCode(s.accent.preset) << "\n";
  out << "accent_hue=" << s.accent.hue << "\n";
  out << "accent_brightness=" << s.accent.brightness << "\n";
  out << "accent_saturation=" << s.accent.saturation << "\n";
  out << "pointer_colour=" << accentCode(s.pointer.preset) << "\n";
  out << "pointer_hue=" << s.pointer.hue << "\n";
}

void videoSettingsSectionLine(std::ostream& out, const Settings& s) {
  out << "video_settings_section=" << (s.videoSection == VideoSection::ThisVideo ? "this_video" :
                                       s.videoSection == VideoSection::Audio ? "audio" : "display") << "\n";
}

void resolutionAndFoveationLines(std::ostream& out, const Settings& s) {
  if (s.videoResolution > 0)
    out << "video_resolution=" << s.videoResolution << "\n";
  else if (s.legacyRenderScale > 0)
    out << "render_scale=" << s.legacyRenderScale << "\n";  // not settled yet: kept as it was
  if (s.videoResolutionPixels > 0)
    out << "video_resolution_pixels=" << s.videoResolutionPixels << "\n";
  if (s.resolutionNotice) out << "resolution_notice=1\n";
  out << "foveation=" << foveationLevelName(s.foveation) << "\n";
  out << "show_foveation=" << s.showFoveation << "\n";
}

void foveationShapeLines(std::ostream& out, const Settings& s) {
  out << "sharp_bins=" << s.sharpBins << "\n";
  out << "foveation_ring=" << s.foveationRing << "\n";
  out << "foveation_outside=" << s.foveationOutside << "\n";
}

void refreshRatePresetAndFocusLines(std::ostream& out, const Settings& s) {
  out << "refresh_rate=" << s.refreshRate << "\n";
  out << "performance_preset=" << performancePresetName(s.performancePreset) << "\n";
  out << focusSettingLines(s.focus, s.focusPrefs);
}

void afterVideoLine(std::ostream& out, const Settings& s) {
  out << "after_video=" << (s.afterVideo == AfterVideo::Stop ? "stop" : "next") << "\n";
}

constexpr const char* kSponsorChoices[] = {"automatic", "floating", "bar", "show", "off"};

void sponsorBlockLines(std::ostream& out, const Settings& s) {
  writeLine(out, "sponsorblock", TrueIfOne{}, s.sponsorBlock.enabled);
  for (int i = 0; i < static_cast<int>(SponsorCategory::Count); ++i) {
    const auto category = static_cast<SponsorCategory>(i);
    const auto choice = s.sponsorBlock.choice(category);
    out << "sponsorblock_" << sponsorCategory(category).name << "=" << kSponsorChoices[static_cast<int>(choice)] << "\n";
  }
}

void appLockLines(std::ostream& out, const Settings& s) {
  out << "app_lock_wrong_tries=" << s.appLockWrongTries << "\n";
  for (const auto& source : s.lockedSources) out << "app_lock_source=" << source.id << "\t" << source.also << "\n";
}

void maxVolumeLine(std::ostream& out, const Settings& s) {
  out << "max_volume=" << s.maxVolume << "\n";
}

void roomSeatLines(std::ostream& out, const Settings& s) {
  for (int i = 0; i < kEnvironmentCount; ++i)
    if (!s.roomSeat[i].empty())
      out << "room_seat_" << environmentName(static_cast<Environment>(i)) << "=" << s.roomSeat[i] << "\n";
}

void screenServerAndScriptLines(std::ostream& out, const Settings& s) {
  out << "screen_distance_cm=" << s.screen.distance * 100 << "\n";
  out << "screen_height_cm=" << s.screen.height * 100 << "\n";
  out << "screen_elevation_cm=" << s.screen.elevation * 100 << "\n";
  out << "screen_curve=" << s.screen.curve << "\n";
  out << stashSettingLines(s.stash, s.otherServers);
  out << "script_enabled=" << (s.scripts.enabled ? 1 : 0) << "\n";
  out << "script_address=" << s.scripts.address << "\n";
  out << "script_offset_ms=" << s.scripts.offsetMs << "\n";
  out << "script_range_low=" << s.scripts.rangeLow << "\n";
  out << "script_range_high=" << s.scripts.rangeHigh << "\n";
}

void controllerLines(std::ostream& out, const Settings& s) {
  if (s.controllersSeen != ControllerType::Count)
    out << "controllers=" << controllerLayout(s.controllersSeen).id << "\n";
  for (int t = 0; t < kControllerTypes; ++t) {
    const ControllerType type = static_cast<ControllerType>(t);
    out << "buttons_" << controllerLayout(type).id << "=" << s.controls.line(type) << "\n";
    out << "gestures_" << controllerLayout(type).id << "=" << s.gestures.line(type) << "\n";
  }
}

// Every key, as written.
std::string allLines(const Settings& s) {
  using namespace value_range;
  std::ostringstream out;
#define SETTING(type, field, key, init, codec) writeLine(out, key, codec, s.field);
#define FRAME_SETTING(type, field, key, init, frameInit, codec) writeLine(out, key, codec, s.field);
#define SETTING_LINES(writer) writer(out, s);
#include "settings_list.h"
#undef SETTING
#undef FRAME_SETTING
#undef SETTING_LINES
  return out.str();
}

// A key of settings_list.h's plain settings read into `s`; false for any
// other key.
bool readListed(const std::string& name, const std::string& value, Settings& s) {
  using namespace value_range;
#define SETTING(type, field, key, init, codec) \
  if (name == key) {                           \
    codec.read(value, s.field);                \
    return true;                               \
  }
#define FRAME_SETTING(type, field, key, init, frameInit, codec) SETTING(type, field, key, init, codec)
#define SETTING_LINES(writer)
#include "settings_list.h"
#undef SETTING
#undef FRAME_SETTING
#undef SETTING_LINES
  return false;
}

std::map<std::string, std::string> lineMap(const Settings& s) {
  std::istringstream in(allLines(s));
  std::map<std::string, std::string> out;
  for (auto& [key, value] : entries(in)) out[key] = value;
  return out;
}

}  // namespace

static Settings readEntries(Settings s, const Entries& file, bool oldFoveation);

fs::path configDir() {
  fs::path base;
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
    base = xdg;
  } else {
    const char* home = std::getenv("HOME");
    base = fs::path(home ? home : ".") / ".config";
  }
  const fs::path dir = base / kAppName;
  // Once: take over what was kept under the player's former name.
  static bool checked = false;
  if (!checked) {
    checked = true;
    std::error_code ec;
    const fs::path old = base / "vrplayer";
    if (!fs::exists(dir, ec) && fs::is_directory(old, ec)) fs::rename(old, dir, ec);
  }
  return dir;
}

fs::path dataDir() {
  // The XDG spec ignores a relative path.
  if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg == '/')
    return fs::path(xdg) / kAppName;
  const char* home = std::getenv("HOME");
  return fs::path(home ? home : ".") / ".local" / "share" / kAppName;
}

fs::path cacheDir() {
  if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg == '/')
    return fs::path(xdg) / kAppName;
  const char* home = std::getenv("HOME");
  return fs::path(home ? home : ".") / ".cache" / kAppName;
}

// What new profiles start with, Frame : desktop.
constexpr PerformancePreset kDefaultPerformancePreset =
    kStandaloneHeadset ? PerformancePreset::High : PerformancePreset::Balanced;

Settings defaultSettings() {
  Settings s;
  s.videoResolution = kDefaultVideoResolution;
  s.performancePreset = kDefaultPerformancePreset;
  // The Frame's own (docs/frame-plan.md, W4); its resolutions are in eye_resolution.h.
  if (kStandaloneHeadset) {
#define SETTING(type, field, key, init, codec)
#define FRAME_SETTING(type, field, key, init, frameInit, codec) s.field = frameInit;
#define SETTING_LINES(writer)
#include "settings_list.h"
#undef SETTING
#undef FRAME_SETTING
#undef SETTING_LINES
  }
  return s;
}

Settings loadSettings() {
  Settings s = defaultSettings();
  // Without video_resolution, settled at start: from render_scale or the default.
  s.videoResolution = 0;
  std::ifstream in(settingsPath());
  if (in && chmod(settingsPath().c_str(), 0600) != 0)
    std::fprintf(stderr, "Could not restrict settings permissions\n");
  Entries file = entries(in);
  // A profile from before presets keeps its values (settlePerformancePreset).
  if (in.is_open()) s.performancePreset = PerformancePreset::Custom;
  // Sparse old profiles also used three sharp bins. Keep that picture once;
  // the separate marker disambiguates the renamed Medium and High levels.
  const bool oldFoveation = in.is_open() && std::none_of(file.begin(), file.end(), [](const auto& e) {
    return e.first == "foveation_version" && e.second == "2";
  });
  if (oldFoveation) s.sharpBins = 3;
  const bool current = std::any_of(file.begin(), file.end(), [](const auto& e) {
    return e.first + "=" + e.second == kFormatLine;
  });
  if (!current && kStandaloneHeadset) {
    // An older file has every key, chosen or not (on the Frame, often copied
    // from the desktop): a value that is the desktop's default was most
    // likely left alone, so the Frame's default applies instead.
    const auto shared = lineMap(Settings{});
    file.erase(std::remove_if(file.begin(), file.end(),
                              [&](const auto& e) {
                                // background=1: the desktop's default before environment=.
                                if (e.first == "background") return e.second == "1";
                                const auto d = shared.find(e.first);
                                return !focusKey(e.first) && e.first != "foveation" &&
                                       e.first != "sharp_bins" && e.first != "foveation_ring" &&
                                       e.first != "ring" && d != shared.end() &&
                                       d->second == e.second;
                              }),
               file.end());
  }
  return readEntries(s, file, oldFoveation);
}

// Reads settings.conf's entries over `s`. oldFoveation: the file is from
// before foveation_version=2.
static Settings readEntries(Settings s, const Entries& file, bool oldFoveation) {
  using namespace value_range;
  FocusSettingsReader focus;
  StashSettingsReader servers(s.stash, s.otherServers);
  bool focusRead = false;  // else the focus stays as in `s`
  // An older file's night-sky switch counts where it has no environment= line.
  const bool environmentSet =
      std::any_of(file.begin(), file.end(), [](const auto& e) { return e.first == "environment"; });
  for (const auto& [key, value] : file) {
    if (readListed(key, value, s)) continue;
    if (key == "background") {
      if (!environmentSet) s.environment = value != "0" ? Environment::NightSky : Environment::None;
      continue;
    }
    if (key == "accent") s.accent.preset = accentPreset(value);
    else if (key == "accent_hue") s.accent.hue = std::clamp(std::atoi(value.c_str()), kAccentHue.least, kAccentHue.most);
    else if (key == "accent_brightness")
      s.accent.brightness = std::clamp(std::atoi(value.c_str()), kPercent.least, kPercent.most);
    else if (key == "accent_saturation")
      s.accent.saturation = std::clamp(std::atoi(value.c_str()), kPercent.least, kPercent.most);
    else if (key == "pointer_colour") s.pointer.preset = pointerPreset(value);
    else if (key == "pointer_hue")
      s.pointer.hue = std::clamp(std::atoi(value.c_str()), kAccentHue.least, kAccentHue.most);
    else if (key == "passthrough") continue;  // old global value is not carried into videos
    else if (key == "gaze_correction_learned") continue;  // earlier sittings' eye tracker error: not used
    else if (key == "foveation_learned") continue;  // the app's own gaze correction, removed
    else if (key == "video_settings_section")
      s.videoSection = value == "this_video" ? VideoSection::ThisVideo :
                       value == "audio" ? VideoSection::Audio : VideoSection::Display;
    else if (key == "render_scale")
      s.legacyRenderScale = std::clamp(std::atoi(value.c_str()), kRenderScale.least, kRenderScale.most);
    else if (key == "video_resolution")
      s.videoResolution = std::clamp(std::atoi(value.c_str()), kMinResolution, kMaxResolution);
    else if (key == "video_resolution_pixels")
      s.videoResolutionPixels = std::max(0, std::atoi(value.c_str()));
    else if (key == "resolution_notice") s.resolutionNotice = value == "1";
    else if (key == "foveation") parseFoveationLevel(value, s.foveation);
    else if (key == "show_foveation") s.showFoveation = std::atoi(value.c_str()) > 0;
    else if (key == "sharp_bins") s.sharpBins = value == "1" ? 1 : 3;
    else if (key == "foveation_ring" || key == "ring") s.foveationRing = value != "0" && value != "off";
    else if (key == "foveation_outside") s.foveationOutside = value == "2" ? 2 : 4;
    else if (key == "refresh_rate") {
      const int hz = std::atoi(value.c_str());
      if (std::count(std::begin(kRefreshRates), std::end(kRefreshRates), hz)) s.refreshRate = hz;
    }
    else if (key == "performance_preset") s.performancePreset = parsePerformancePreset(value);
    else if (key == "after_video") s.afterVideo = value == "stop" ? AfterVideo::Stop : AfterVideo::Next;
    else if (key == "sponsorblock") TrueIfOne{}.read(value, s.sponsorBlock.enabled);
    else if (key.rfind("sponsorblock_", 0) == 0) {
      if (const auto category = sponsorCategoryNamed(key.substr(13)))
        for (size_t i = 0; i < std::size(kSponsorChoices); ++i)
          if (value == kSponsorChoices[i]) s.sponsorBlock.set(*category, static_cast<SponsorChoice>(i));
    }
    else if (key == "app_lock_wrong_tries") s.appLockWrongTries = std::max(0, std::atoi(value.c_str()));
    else if (key == "app_lock_source") {
      const size_t tab = value.find('\t');
      if (tab != 0 && !value.empty())
        s.lockedSources.push_back({value.substr(0, tab), tab == std::string::npos ? "" : value.substr(tab + 1)});
    }
    else if (key == "max_volume") s.maxVolume = maxVolumeChoice(std::atoi(value.c_str()));
    else if (key.rfind("room_seat_", 0) == 0) {
      Environment room;
      if (parseEnvironment(key.substr(10), room)) s.roomSeat[static_cast<int>(room)] = value;
    }
    else if (key == "screen_distance_cm") s.screen.distance = std::atof(value.c_str()) / 100;
    else if (key == "screen_height_cm") s.screen.height = std::atof(value.c_str()) / 100;
    else if (key == "screen_elevation_cm") s.screen.elevation = std::atof(value.c_str()) / 100;
    else if (key == "screen_curve") s.screen.curve = static_cast<float>(std::atof(value.c_str()));
    else if (key == "script_enabled") s.scripts.enabled = value == "1";
    else if (key == "script_address") s.scripts.address = value;
    else if (key == "script_offset_ms")
      s.scripts.offsetMs = std::clamp(std::atoi(value.c_str()), kScriptOffset.least, kScriptOffset.most);
    else if (key == "script_range_low") s.scripts.rangeLow = std::atoi(value.c_str());
    else if (key == "script_range_high") s.scripts.rangeHigh = std::atoi(value.c_str());
    else if (key == "controllers") s.controllersSeen = controllerTypeById(value);
    else if (key.rfind("buttons_", 0) == 0) {
      for (int t = 0; t < kControllerTypes; ++t)
        if (key.compare(8, std::string::npos, controllerLayout(static_cast<ControllerType>(t)).id) == 0)
          s.controls.read(static_cast<ControllerType>(t), value);
    }
    else if (key.rfind("gestures_", 0) == 0) {
      for (int t = 0; t < kControllerTypes; ++t)
        if (key.compare(9, std::string::npos, controllerLayout(static_cast<ControllerType>(t)).id) == 0)
          s.gestures.read(static_cast<ControllerType>(t), value);
    }
    else if (!servers.read(key, value)) focusRead |= focus.read(key, value);
  }
  servers.finish();
  if (oldFoveation)
    s.foveationOutside = s.foveation == FoveationLevel::Medium ? 2 : 4;
  s.foveation = foveationLevel(s.foveation != FoveationLevel::Off, s.sharpBins,
                              s.foveationRing, s.foveationOutside);
  if (focusRead) focus.finish(s.focus, s.focusPrefs);
  s.screen = s.screen.clamped();
  s.scripts.rangeLow = std::clamp(s.scripts.rangeLow, kScriptStroke.least, kScriptStroke.most - kScriptRangeGap);
  s.scripts.rangeHigh = std::clamp(s.scripts.rangeHigh, s.scripts.rangeLow + kScriptRangeGap, kScriptStroke.most);
  return s;
}

static void writeSettings(const Settings& s) {
  const fs::path path = settingsPath();
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ostringstream out;
  auto defaults = lineMap(defaultSettings());
  {
    // ... and those of a media server's setup that isn't the first kind's.
    std::istringstream servers(stashDefaultLines());
    for (auto& [key, value] : entries(servers)) defaults.emplace(key, value);
  }
  std::istringstream lines(allLines(s));
  out << kFormatLine << "\nfoveation_version=2\n";
  for (const auto& [key, value] : entries(lines)) {
    // focus_enabled stays: without it, an Off focus mode reads as focus off
    // for all; performance_preset too: without it, the profile is from before presets.
    const auto d = defaults.find(key);
    if (key == "focus_enabled" || key == "performance_preset" || key == "foveation" ||
        key == "sharp_bins" || key == "foveation_ring" || key == "foveation_outside" ||
        d == defaults.end() || d->second != value)
      out << key << "=" << value << "\n";
  }
  if (!replaceFile(path, out.str(), true)) std::fprintf(stderr, "Could not save settings\n");
}

static std::atomic<bool> held{false};  // read by Stash's sync worker too

// The newest settings not yet written, and when the last write began. A write
// is queued only when there are none, runs at least kWriteGap after the last
// and takes the newest: a slider dragged (a save a frame) writes the file at
// once, then twice a second, ending with its last value.
static struct {
  std::mutex mutex;
  std::optional<Settings> settings;
  std::chrono::steady_clock::time_point writtenAt;
} unsaved;
constexpr std::chrono::milliseconds kWriteGap{500};

void saveSettings(const Settings& s) {
  if (held) return;
  std::lock_guard<std::mutex> lock(unsaved.mutex);
  const bool queued = unsaved.settings.has_value();
  unsaved.settings = s;
  if (queued) return;
  queueConfigWork(
      [] {
        std::unique_lock<std::mutex> lock(unsaved.mutex);
        const Settings s = std::move(*unsaved.settings);
        unsaved.settings.reset();
        unsaved.writtenAt = std::chrono::steady_clock::now();
        lock.unlock();
        writeSettings(s);
      },
      unsaved.writtenAt + kWriteGap);
}

void holdSettings(bool hold) { held = hold; }

bool settingsHeld() { return held; }

std::string settingLines(const Settings& s, const std::vector<std::string>& keys) {
  std::istringstream lines(allLines(s));
  std::string out;
  for (const auto& [key, value] : entries(lines))
    if (std::find(keys.begin(), keys.end(), key) != keys.end()) out += key + "=" + value + "\n";
  return out;
}

void readSettingLines(std::istream& in, const std::vector<std::string>& keys, Settings& s) {
  Entries file = entries(in);
  file.erase(std::remove_if(file.begin(), file.end(),
                            [&](const auto& e) {
                              return std::find(keys.begin(), keys.end(), e.first) == keys.end();
                            }),
             file.end());
  auto find = [&](const char* key) {
    return std::find_if(file.begin(), file.end(), [&](const auto& e) { return e.first == key; });
  };
  // A foveation level without its shape (foveation=low): the level's.
  const auto level = find("foveation");
  if (level != file.end() && find("sharp_bins") == file.end() &&
      find("foveation_ring") == file.end() && find("foveation_outside") == file.end()) {
    FoveationLevel l = FoveationLevel::High;
    int bins, outside;
    bool ring;
    parseFoveationLevel(level->second, l);
    foveationPreset(l, bins, ring, outside);
    file.insert(file.end(), {{"sharp_bins", std::to_string(bins)},
                             {"foveation_ring", ring ? "1" : "0"},
                             {"foveation_outside", std::to_string(outside)}});
  }
  // Only so that an Off focus mode stays Off (FocusSettingsReader::finish):
  // the focus preferences are not preset keys.
  const bool focus = std::any_of(file.begin(), file.end(),
                                 [](const auto& e) { return e.first.rfind("focus2_", 0) == 0; });
  if (focus) file.emplace_back("focus_enabled", "1");
  const FocusPreferences preferences = s.focusPrefs;
  s = readEntries(std::move(s), file, false);
  s.focusPrefs = preferences;
}
