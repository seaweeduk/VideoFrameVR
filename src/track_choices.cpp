// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "track_choices.h"

#include <tuple>

#include "file_util.h"
#include "playback_state.h"
#include "remote.h"
#include "server_json.h"

namespace {

using json = nlohmann::json;
using Source = TrackChoice::Source;

// A browser path or a credential-free share locator. Never reopen an
// arbitrary protocol, or store an mpv URL, as a subtitle file.
bool subtitlePath(const std::string& path) {
  if (path.empty() || !validUtf8(path) || !isSubtitleFile(path)) return false;
  if (path.front() == '/') return true;
  if (!remote::isRemote(path)) return false;
  const size_t start = path.find("://") + 3;
  const size_t slash = path.find('/', start);
  return slash != std::string::npos && slash > start && path.find('@', start) > slash;
}

json encode(const TrackChoice& t) {
  if (t.source == Source::Off) return "off";
  json j = {{"external", t.source == Source::External}, {"forced", t.forced},
            {"commentary", t.commentary}, {"channels", t.channels},
            {"lang", t.lang}, {"codec", t.codec}, {"title", t.title}};
  if (t.hearingImpaired) j["hearingImpaired"] = *t.hearingImpaired;
  if (t.visualImpaired) j["visualImpaired"] = *t.visualImpaired;
  if (t.source == Source::External && subtitlePath(t.file)) j["file"] = t.file;
  if (t.alike > 1) j["alike"] = t.alike, j["place"] = t.place;
  return j;
}

std::optional<TrackChoice> decode(const json& object, const char* key, bool subtitle) {
  const auto it = object.find(key);
  if (it == object.end()) return {};
  TrackChoice t;
  if (subtitle && *it == "off") {
    t.source = Source::Off;
    return t;
  }
  const auto& j = *it;
  for (const char* field : {"lang", "codec", "title"})
    if (!j.contains(field) || !j[field].is_string()) return {};
  for (const char* field : {"external", "forced", "commentary"})
    if (!j.contains(field) || !j[field].is_boolean()) return {};
  for (const char* field : {"hearingImpaired", "visualImpaired"})
    if (j.contains(field) && !j[field].is_boolean()) return {};
  if (!j.contains("channels") || !j["channels"].is_number_integer() ||
      j["channels"] < 0 || j["channels"] > 256)
    return {};
  t.source = server_json::flag(j, "external") ? Source::External : Source::Embedded;
  t.forced = server_json::flag(j, "forced");
  t.commentary = server_json::flag(j, "commentary");
  if (j.contains("hearingImpaired")) t.hearingImpaired = server_json::flag(j, "hearingImpaired");
  if (j.contains("visualImpaired")) t.visualImpaired = server_json::flag(j, "visualImpaired");
  t.channels = server_json::number<int>(j, "channels");
  t.lang = server_json::text(j, "lang");
  t.codec = server_json::text(j, "codec");
  t.title = server_json::text(j, "title");
  const auto path = server_json::text(j, "file");
  if (subtitle && t.source == Source::External && subtitlePath(path)) t.file = path;
  const int alike = server_json::number<int>(j, "alike"), place = server_json::number<int>(j, "place");
  if (place >= 0 && place < alike) t.alike = alike, t.place = place;
  return t;
}

TrackChoice describe(const Track& track) {
  TrackChoice choice;
  choice.source = track.external ? Source::External : Source::Embedded;
  choice.lang = lowerCase(track.lang);
  choice.codec = lowerCase(track.codec);
  choice.title = foldFileName(track.title);
  choice.forced = track.forced;
  choice.commentary = track.commentary;
  choice.hearingImpaired = track.hearingImpaired;
  choice.visualImpaired = track.visualImpaired;
  choice.channels = track.channels;
  return choice;
}

std::vector<const Track*> matching(const TrackChoice& choice, const std::vector<Track>& tracks,
                                   const std::string& type) {
  const std::string url = choice.file.empty() ? std::string() : remote::mpvUrl(choice.file, true);
  std::vector<const Track*> found;
  for (const Track& track : tracks) {
    if (track.type != type) continue;
    // A browsed correction can have the same name and metadata as a sidecar.
    // Leave it to the player to reopen the chosen file when it isn't here.
    if (!url.empty() && track.externalFile != url) continue;
    if (choice.matches(describe(track))) found.push_back(&track);
  }
  return found;
}

}  // namespace

TrackChoice TrackChoice::describe(const Track& track, const std::vector<Track>& tracks) {
  TrackChoice choice = ::describe(track);
  choice.keepPlace(track, matching(choice, tracks, track.type));
  return choice;
}

bool TrackChoice::matches(const TrackChoice& t) const {
  return source != Source::Off && (!lang.empty() || !codec.empty() || !title.empty()) &&
         source == t.source && forced == t.forced && commentary == t.commentary &&
         (!hearingImpaired || hearingImpaired == t.hearingImpaired) &&
         (!visualImpaired || visualImpaired == t.visualImpaired) &&
         lang == t.lang && codec == t.codec && title == t.title &&
         (!channels || !t.channels || channels == t.channels);
}

const Track* TrackChoice::match(const std::vector<Track>& tracks, const char* type) const {
  const Track* found = among(matching(*this, tracks, type));
  if (found || !fromLastVideo || lang.empty() || lang == "und") return found;
  const auto kind = [](const TrackChoice& t) {
    return std::make_tuple(t.lang, t.forced, t.commentary, t.visualImpaired.value_or(false));
  };
  std::tuple<bool, bool, bool, bool> closest;
  for (const Track& track : tracks) {
    const TrackChoice t = ::describe(track);
    if (track.type != type || kind(t) != kind(*this)) continue;
    const auto close = std::make_tuple(t.hearingImpaired == hearingImpaired, t.source == source,
                                       t.title == title, t.channels == channels);
    if (found && close <= closest) continue;
    found = &track;
    closest = close;
  }
  return found;
}

std::string trackChoicesJson(const TrackChoices& choices) {
  if (choices.empty()) return {};
  json j = json::object();
  if (choices.audio) j["audio"] = encode(*choices.audio);
  if (choices.subtitle) j["subtitle"] = encode(*choices.subtitle);
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

TrackChoices parseTrackChoices(const std::string& text) {
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return {};
  return {decode(j, "audio", false), decode(j, "subtitle", true)};
}
