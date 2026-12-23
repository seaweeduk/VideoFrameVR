// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

// Shared by the video details and Relay directory readers.
namespace deovr {

// A string field, empty if absent or not a string.
inline std::string text(const nlohmann::json& object, const char* key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

inline std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// An http(s) address with nothing in it that isn't part of one.
inline bool link(const std::string& address) {
  const std::string start = lower(address.substr(0, 8));
  if (start.rfind("http://", 0) != 0 && start.rfind("https://", 0) != 0) return false;
  // A line break or other control character is never part of an address,
  // and mpv takes some of them as the start of another file.
  return std::none_of(address.begin(), address.end(),
                      [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

// The JSON in `body`, or a discarded value if it isn't JSON or nests
// arrays and objects deeper than `depth` (the reader recurses as deep).
inline nlohmann::json parse(std::string_view body, int depth) {
  int level = 0;
  bool quoted = false, escaped = false;
  for (const char c : body) {
    if (quoted) {
      if (escaped) escaped = false;
      else if (c == '\\') escaped = true;
      else if (c == '"') quoted = false;
    } else if (c == '"') {
      quoted = true;
    } else if (c == '[' || c == '{') {
      if (++level > depth) return nlohmann::json(nlohmann::json::value_t::discarded);
    } else if (c == ']' || c == '}') {
      --level;
    }
  }
  return nlohmann::json::parse(body, nullptr, false);
}

// The `videoframevr` object of a row, a list or a reply; empty if none.
inline const nlohmann::json& ours(const nlohmann::json& object) {
  static const nlohmann::json none = nlohmann::json::object();
  const auto it = object.find("videoframevr");
  return it != object.end() && it->is_object() ? *it : none;
}

inline bool live(const nlohmann::json& row) {
  const auto it = ours(row).find("live");
  return it != ours(row).end() && it->is_boolean() && it->get<bool>();
}

// The highest-resolution HTTP source in one DeoVR encoding.
inline std::string bestVideoSource(const nlohmann::json& encoding) {
  const auto sources = encoding.find("videoSources");
  if (sources == encoding.end() || !sources->is_array()) return {};
  std::string best;
  double most = -1;
  for (const auto& source : *sources) {
    const std::string url = text(source, "url");
    const auto lines = source.find("resolution");
    const double height = lines != source.end() && lines->is_number() ? lines->get<double>() : 0;
    if (link(url) && height > most) {
      best = url;
      most = height;
    }
  }
  return best;
}

}  // namespace deovr
