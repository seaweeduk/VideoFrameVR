// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "deovr_details.h"

#include "deovr_json.h"
#include "title_timeline.h"
#include "value_ranges.h"

#include <cmath>
#include <limits>
#include <map>
#include <optional>

namespace deovr {

namespace {

using nlohmann::json;

constexpr int kMaxDepth = 32;

// Twitch can report one continuous mute as several adjoining intervals.
// Keep even a one-second gap audible. The playback key stays opaque.
std::shared_ptr<TitleTimeline> mutedSections(const json& own) {
  const auto rows = own.find("segments");
  if (rows == own.end() || !rows->is_array() || rows->size() > 1024) return {};
  std::vector<TitleSegment> marks;
  for (const auto& row : *rows) {
    if (text(row, "kind") != "muted") continue;
    const auto begin = row.find("begin"), end = row.find("end");
    if (begin == row.end() || !begin->is_number_unsigned() ||
        end == row.end() || !end->is_number_unsigned()) continue;
    const double a = begin->get<double>(), b = end->get<double>();
    if (a < b && b <= std::numeric_limits<uint32_t>::max())
      marks.push_back({TitleSegment::Kind::Muted, a, b});
  }
  if (marks.empty()) return {};
  std::sort(marks.begin(), marks.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
  auto timeline = std::make_shared<TitleTimeline>();
  auto& merged = timeline->segments;
  for (const auto& mark : marks) {
    if (merged.empty() || mark.begin > merged.back().end) merged.push_back(mark);
    else merged.back().end = std::max(merged.back().end, mark.end);
  }
  return timeline;
}

std::optional<double> seconds(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end() || !it->is_number()) return {};
  const double t = it->get<double>();
  if (t >= 0 && t <= std::numeric_limits<uint32_t>::max()) return t;
  return {};
}

std::shared_ptr<const TitleTimeline> markers(const json& own, bool sponsorBlock) {
  auto timeline = mutedSections(own);
  const auto data = own.find("sponsorblock");
  if (!sponsorBlock || data == own.end() || !data->is_object()) return timeline;
  if (!timeline) timeline = std::make_shared<TitleTimeline>();
  timeline->highlight = seconds(*data, "highlight");
  const auto label = data->find("exclusive_access");
  timeline->exclusiveAccess = label != data->end() && label->is_boolean() && label->get<bool>();
  const auto rows = data->find("segments");
  if (rows != data->end() && rows->is_array() && rows->size() <= 512) {
    for (const auto& row : *rows) {
      const auto category = sponsorCategoryNamed(text(row, "category"));
      if (!category || !sponsorInterval(*category)) continue;
      const auto begin = seconds(row, "begin"), end = seconds(row, "end");
      if (begin && end && *begin < *end) timeline->sponsorMarks.push_back({*category, *begin, *end});
    }
  }
  if (timeline->segments.empty() && !timeline->hasSponsorBlock()) return {};
  return timeline;
}

// DeoVR's screenType and stereoMode, and Relay's "eac" for YouTube's
// cubemap; none for a word it doesn't use. In a video's details, or one of
// its sources' own.
std::optional<VideoFormat> format(const json& object) {
  const std::string screen = lower(text(object, "screenType")), stereo = lower(text(object, "stereoMode"));
  VideoFormat f;
  if (screen == "flat") f.projection = Projection::Flat;
  else if (screen == "dome") f.projection = Projection::Equirect180;
  else if (screen == "sphere") f.projection = Projection::Equirect360;
  else if (screen == "fisheye") f.projection = Projection::Fisheye180;
  else if (screen == "mkx200") f.projection = Projection::Fisheye200;
  else if (screen == "rf52") f.projection = Projection::Fisheye190;
  else if (screen == "eac") f.projection = Projection::EquiAngularCubemap;
  else return std::nullopt;
  if (stereo == "sbs") f.stereo = StereoLayout::SideBySide;
  else if (stereo == "tb") f.stereo = StereoLayout::TopBottom;
  else if (stereo.empty() || stereo == "off") f.stereo = StereoLayout::Mono;
  else return std::nullopt;
  return f;
}

int positive(const json& object, const char* key, int most) {
  const auto it = object.find(key);
  if (it == object.end() || !it->is_number()) return 0;
  const double n = it->get<double>();
  return n > 0 && n <= most ? static_cast<int>(std::round(n)) : 0;
}

std::shared_ptr<StreamQualities> qualities(const json& encodings, const std::vector<std::string>& codecs) {
  if (!encodings.is_array()) return {};
  std::map<int, StreamSource, std::greater<int>> sizes;
  for (const json& encoding : encodings) {
    if (!encoding.is_object()) continue;
    std::string codec = lower(text(encoding, "name"));
    if (codec == "h265") codec = "hevc";
    if (!codec.empty() && std::find(codecs.begin(), codecs.end(), codec) == codecs.end()) continue;
    const auto sources = encoding.find("videoSources");
    if (sources == encoding.end() || !sources->is_array()) continue;
    for (const auto& source : *sources) {
      const json& extra = ours(source);
      StreamSource s{text(source, "url"), text(extra, "sound")};
      if (!link(s.path) || (extra.contains("sound") && !link(s.sound))) continue;
      s.requestBytes = positive(extra, "requestBytes", std::numeric_limits<int>::max());
      s.lines = positive(source, "resolution", value_range::kStreamHeight.most);
      s.fps = positive(extra, "fps", 1000);
      s.format = format(extra);
      sizes.try_emplace(s.lines, std::move(s));  // first playable encoding at this size wins
    }
  }
  if (sizes.empty()) return {};
  if (sizes.size() > 1) sizes.erase(0);  // unknown size is a fallback, not a choice
  auto result = std::make_shared<StreamQualities>();
  for (auto& entry : sizes) result->sources.push_back(std::move(entry.second));
  return result;
}

}  // namespace

std::variant<OpenRequest, Unplayable> readDetails(std::string_view body, const std::string& keyIssuer,
                                                  const std::vector<std::string>& codecs, bool sponsorBlock) {
  const json details = parse(body, kMaxDepth);
  if (!details.is_object()) return Unplayable{"failed", {}, {}};
  const std::string title = text(details, "title");
  const json& own = ours(details);
  if (const auto error = own.find("error"); error != own.end() && error->is_object()) {
    std::string reason = text(*error, "reason");
    return Unplayable{reason.empty() ? "failed" : std::move(reason), text(*error, "message"), title};
  }
  OpenRequest r;
  r.path = text(details, "path");
  if (!link(r.path)) r.path.clear();
  std::shared_ptr<StreamQualities> choices;
  if (r.path.empty()) {
    const auto encodings = details.find("encodings");
    if (encodings != details.end()) {
      choices = qualities(*encodings, codecs);
      if (choices) r.path = choices->sources.front().path;
      // Sources there, none this device decodes.
      if (r.path.empty() && encodings->is_array() && !encodings->empty()) return Unplayable{"unsupported", {}, title};
    }
  }
  if (r.path.empty()) return Unplayable{"failed", {}, title};
  if (auto preview = text(own, "preview"); link(preview)) {
    if (!choices) choices = std::make_shared<StreamQualities>(StreamQualities{{StreamSource{r.path}}});
    choices->preview = {std::move(preview), std::chrono::steady_clock::now() + std::chrono::seconds(positive(own, "previewIn", 60))};
  }
  r.qualities = std::move(choices);
  r.title = title;
  r.format = format(details);
  if (const std::string key = text(own, "key"); !key.empty()) r.key = VideoKey{keyIssuer, key};
  if (const auto start = own.find("start"); start != own.end() && start->is_number()) {
    const double at = start->get<double>();
    if (std::isfinite(at) && at >= 0) r.start = at;
  }
  if (const auto resume = own.find("resume"); resume != own.end() && resume->is_boolean()) r.resume = resume->get<bool>();
  r.live = live(details);
  if (const auto chat = own.find("chat"); chat != own.end()) r.chat = *chat == 1;
  if (const auto fallback = own.find("audioFallback"); fallback != own.end())
    r.audioFallback = *fallback == true;
  if (!r.live) r.timeline = markers(own, sponsorBlock);
  return r;
}

}  // namespace deovr
