#include "deovr_details.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>

namespace deovr {

namespace {

using nlohmann::json;

std::string text(const json& object, const char* key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string lower(std::string s) {
  for (char& c : s) c = std::tolower(static_cast<unsigned char>(c));
  return s;
}

bool link(const std::string& address) {
  const std::string start = lower(address.substr(0, 8));
  if (start.rfind("http://", 0) != 0 && start.rfind("https://", 0) != 0) return false;
  // A line break or other control character is never part of an address,
  // and mpv takes some of them as the start of another file.
  return std::none_of(address.begin(), address.end(),
                      [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

// DeoVR's screenType and stereoMode; none for a word it doesn't use.
std::optional<VideoFormat> format(const json& details) {
  const std::string screen = lower(text(details, "screenType")), stereo = lower(text(details, "stereoMode"));
  VideoFormat f;
  if (screen == "flat") f.projection = Projection::Flat;
  else if (screen == "dome") f.projection = Projection::Equirect180;
  else if (screen == "sphere") f.projection = Projection::Equirect360;
  else if (screen == "fisheye") f.projection = Projection::Fisheye180;
  else if (screen == "mkx200") f.projection = Projection::Fisheye200;
  else if (screen == "rf52") f.projection = Projection::Fisheye190;
  else return std::nullopt;
  if (stereo == "sbs") f.stereo = StereoLayout::SideBySide;
  else if (stereo == "tb") f.stereo = StereoLayout::TopBottom;
  else if (stereo.empty() || stereo == "off") f.stereo = StereoLayout::Mono;
  else return std::nullopt;
  return f;
}

// Of `encodings[].videoSources[]`, the address to play: the first encoding
// this device decodes, its source with the most lines.
std::string bestSource(const json& encodings, const std::vector<std::string>& codecs) {
  if (!encodings.is_array()) return {};
  for (const json& encoding : encodings) {
    if (!encoding.is_object()) continue;
    std::string codec = lower(text(encoding, "name"));
    if (codec == "h265") codec = "hevc";
    if (!codec.empty() && std::find(codecs.begin(), codecs.end(), codec) == codecs.end()) continue;
    const auto sources = encoding.find("videoSources");
    if (sources == encoding.end() || !sources->is_array()) continue;
    std::string best;
    double most = -1;
    for (const json& source : *sources) {
      if (!source.is_object()) continue;
      const std::string url = text(source, "url");
      const auto lines = source.find("resolution");
      const double height = lines != source.end() && lines->is_number() ? lines->get<double>() : 0;
      if (link(url) && height > most) {
        best = url;
        most = height;
      }
    }
    if (!best.empty()) return best;
  }
  return {};
}

}  // namespace

std::variant<OpenRequest, Unplayable> readDetails(std::string_view body, const std::string& keyIssuer,
                                                  const std::vector<std::string>& codecs) {
  const json details = json::parse(body, nullptr, false);
  if (!details.is_object()) return Unplayable{"failed", {}, {}};
  const std::string title = text(details, "title");
  static const json none = json::object();
  const auto ours = details.find("videoframevr");
  const json& own = ours != details.end() && ours->is_object() ? *ours : none;
  if (const auto error = own.find("error"); error != own.end() && error->is_object()) {
    std::string reason = text(*error, "reason");
    return Unplayable{reason.empty() ? "failed" : std::move(reason), text(*error, "message"), title};
  }
  OpenRequest r;
  r.path = text(details, "path");
  if (!link(r.path)) r.path.clear();
  if (r.path.empty()) {
    const auto encodings = details.find("encodings");
    if (encodings != details.end()) {
      r.path = bestSource(*encodings, codecs);
      // Sources there, none this device decodes.
      if (r.path.empty() && encodings->is_array() && !encodings->empty()) return Unplayable{"unsupported", {}, title};
    }
  }
  if (r.path.empty()) return Unplayable{"failed", {}, title};
  r.title = title;
  r.format = format(details);
  if (const std::string key = text(own, "key"); !key.empty()) r.key = VideoKey{keyIssuer, key};
  if (const auto start = own.find("start"); start != own.end() && start->is_number()) {
    const double at = start->get<double>();
    if (std::isfinite(at) && at >= 0) r.start = at;
  }
  if (const auto resume = own.find("resume"); resume != own.end() && resume->is_boolean()) r.resume = resume->get<bool>();
  if (const auto live = own.find("live"); live != own.end() && live->is_boolean()) r.live = live->get<bool>();
  return r;
}

}  // namespace deovr
