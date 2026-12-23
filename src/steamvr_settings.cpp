// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "steamvr_settings.h"

#include "aurora_palettes.h"
#include "file_util.h"
#include "openvr_paths.h"
#include "platform.h"
#include "server_json.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// SteamVR's custom palette, from colours of the person's own.
constexpr int kCustomPalette = 1000;

// A number as SteamVR keeps it: a JSON number, or a string that is exactly
// one (it has kept "0").
std::optional<double> number(const json& section, const char* key) {
  const auto it = section.find(key);
  if (it == section.end()) return std::nullopt;
  double value = 0;
  if (it->is_number()) {
    value = it->get<double>();
  } else if (it->is_string()) {
    const std::string& s = it->get_ref<const std::string&>();
    const char* end = s.data() + s.size();
    const auto [at, error] = std::from_chars(s.data(), end, value);
    if (error != std::errc() || at != end) return std::nullopt;
  } else {
    return std::nullopt;
  }
  if (!std::isfinite(value)) return std::nullopt;
  return value;
}

std::optional<int> integer(const json& section, const char* key) {
  const std::optional<double> value = number(section, key);
  if (!value || *value != std::trunc(*value) || std::abs(*value) > 1e9) return std::nullopt;
  return static_cast<int>(*value);
}

std::optional<bool> flag(const json& section, const char* key) {
  const auto it = section.find(key);
  if (it == section.end()) return std::nullopt;
  if (it->is_boolean()) return it->get<bool>();
  if (it->is_string() && (*it == "true" || *it == "false")) return *it == "true";
  const std::optional<int> value = integer(section, key);
  if (value && (*value == 0 || *value == 1)) return *value == 1;
  return std::nullopt;
}

// A value within SteamVR's range for it.
void ranged(const json& section, const char* key, double low, double high, float& out) {
  if (const std::optional<double> value = number(section, key))
    out = static_cast<float>(std::clamp(*value, low, high));
}

// Where SteamVR keeps the settings with nothing registered: on the Frame,
// OpenVR's own folder first, on a PC Steam's.
fs::path unregisteredFile() {
  const char* home = std::getenv("HOME");
  if (!home || !*home) return {};
  fs::path places[] = {fs::path(home) / ".local/share/Steam/config",
                       fs::path(home) / ".config/openvr/config"};
  if (kStandaloneHeadset) std::swap(places[0], places[1]);
  for (const fs::path& place : places) {
    std::error_code error;
    if (fs::is_regular_file(place / "steamvr.vrsettings", error)) return place / "steamvr.vrsettings";
  }
  return {};
}

}  // namespace

SteamvrEnvironment steamvrEnvironmentFrom(const json& file) {
  SteamvrEnvironment e;
  if (!file.is_object()) return e;
  e.fromFile = true;
  const json& s = server_json::member(file, "steamvr");
  if (const std::optional<int> mode = integer(s, "environmentMode"))
    e.style = *mode == 1   ? SteamvrEnvironment::Style::Aurora
              : *mode == 0 ? SteamvrEnvironment::Style::Image
                           : SteamvrEnvironment::Style::Other;
  if (const std::optional<bool> home = flag(s, "enableHomeApp")) e.homeApp = *home;
  // SteamVR shows its first palette for any other number.
  if (const std::optional<int> palette = integer(s, "auroraPalette")) {
    e.customPalette = *palette == kCustomPalette;
    if (*palette >= 0 && *palette < kAuroraPaletteCount) e.palette = *palette;
  }
  ranged(s, "auroraHeight", 0.5, 8, e.height);
  ranged(s, "auroraSpeed", 0.1, 6, e.speed);
  ranged(s, "auroraHueAnimSpeed", 0, 0.125, e.hueSpeed);
  if (const std::optional<bool> aware = flag(s, "contentAwareAuroraColor")) e.contentAware = *aware;
  // SteamVR takes 1 for none or less, and at most 4.
  if (const std::optional<double> brightness = number(s, "auroraColorBrightness"))
    e.colourBrightness = *brightness <= 0 ? 1.0f : static_cast<float>(std::min(*brightness, 4.0));
  return e;
}

SteamvrEnvironment readSteamvrEnvironment() {
  // The folder SteamVR uses is the first registered.
  const std::vector<std::string> config = openvr_paths::registered("config");
  const fs::path file = config.empty() ? unregisteredFile() : fs::path(config.front()) / "steamvr.vrsettings";
  return file.empty() ? SteamvrEnvironment{} : steamvrEnvironmentFrom(openvr_paths::readJson(file));
}

std::string SteamvrEnvironment::describe() const {
  char line[256];
  if (!fromFile) return "SteamVR environment: no settings found, SteamVR's defaults";
  if (!aurora() || customPalette) {
    std::snprintf(line, sizeof(line), "SteamVR environment: %s%s%s, the SteamVR look keeps its defaults",
                  style == Style::Aurora ? "Aurora" : style == Style::Image ? "Image" : "an unknown style",
                  homeApp ? " with SteamVR Home" : "",
                  customPalette ? " with a custom palette (not supported)" : "");
    return line;
  }
  std::snprintf(line, sizeof(line),
                "SteamVR environment: Aurora, palette %d, height %.2f, speed %.2f, rainbow %.3f, "
                "content-aware colour %s, brightness %.2f",
                palette, height, speed, hueSpeed, contentAware ? "on" : "off", colourBrightness);
  return line;
}

void SteamvrSettings::start() {
  if (state_ != State::Unread) return;
  auto done = std::make_shared<std::promise<SteamvrEnvironment>>();
  reading_ = done->get_future();
  queueConfigWork([done] {
    SteamvrEnvironment read;
    try {
      read = readSteamvrEnvironment();
    } catch (...) {
    }
    std::printf("%s\n", read.describe().c_str());
    done->set_value(read);
  });
  state_ = State::Reading;
}

const SteamvrEnvironment& SteamvrSettings::environment() {
  if (state_ == State::Unread) start();
  if (state_ == State::Reading &&
      reading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    environment_ = reading_.get();
    state_ = State::Read;
  }
  return environment_;
}
