// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "video_settings_json.h"

#include "server_json.h"
#include "value_ranges.h"
#include "video_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

#include <nlohmann/json.hpp>

using json = nlohmann::json;
using server_json::flag;
using server_json::number;

namespace {

json colourJson(const KeyColour& c) { return json::array({c.r, c.g, c.b}); }

// A colour stored by colourJson(): false (and `out` as it was) if there is none.
bool colourField(const json& object, const char* key, KeyColour& out) {
  const auto it = object.find(key);
  if (it == object.end() || !it->is_array() || it->size() != 3) return false;
  uint8_t c[3];
  for (int i = 0; i < 3; ++i) {
    const json& v = (*it)[i];
    if (!v.is_number_integer() || v.get<int>() < 0 || v.get<int>() > 255) return false;
    c[i] = static_cast<uint8_t>(v.get<int>());
  }
  out = {c[0], c[1], c[2]};
  return true;
}

// The viewpoint's keys, by ViewAxis.
const char* const kViewpointKeys[] = {"origin_forward", "origin_up", "origin_right"};
static_assert(std::size(kViewpointKeys) == kViewAxes, "a key per ViewAxis");

}  // namespace

std::string settingsJson(const VideoSettings& s) {
  json j = json::object();
  if (s.hasFormat) {
    json format = {{"projection", static_cast<int>(s.format.projection)},
                   {"stereo", static_cast<int>(s.format.stereo)}};
    if (s.format.packing != Packing::Auto) format["packing"] = static_cast<int>(s.format.packing);
    j["format"] = format;
  }
  if (s.brightness) j["brightness"] = s.brightness;
  if (s.contrast) j["contrast"] = s.contrast;
  if (s.saturation) j["saturation"] = s.saturation;
  if (s.balance.warmth) j["warmth"] = s.balance.warmth;
  if (s.balance.tint) j["tint"] = s.balance.tint;
  if (s.balance.exposure) j["exposure"] = s.balance.exposure;
  if (s.zoom != 1.0f) j["zoom"] = std::round(s.zoom * 1000.0) / 1000.0;
  for (int a = 0; a < kViewAxes; ++a)
    if (s.viewpoint.along[a] != 0) j[kViewpointKeys[a]] = s.viewpoint.along[a];
  // Kept off too once chosen by hand, so that it is not switched on by itself.
  if (s.passthroughChosen) j["passthrough"] = s.passthrough;
  if (s.greenCheckVersion > 0)
    j["green_check"] = {{"version", s.greenCheckVersion}, {"found", s.greenScreenFound}};
  if (s.fillCheckVersion > 0) {
    j["fill_check"] = {{"version", s.fillCheckVersion}, {"found", s.fillFound}};
    if (s.fillFound) j["fill_check"]["colour"] = colourJson(s.fillColour);
  }
  if (s.packedMask.has_value()) j["packed_mask"] = *s.packedMask;
  if (s.maskLayersVersion > 0 || s.maskLayersFound)
    j["mask_layers"] = {{"version", s.maskLayersVersion}, {"found", s.maskLayersFound}};
  if (s.secondLayerHidden) j["second_layer_hidden"] = true;
  if (s.formatCheckVersion > 0)
    j["format_check"] = {{"version", s.formatCheckVersion}, {"alike", s.eyesAlike}};
  if (const BarsCheck& b = s.barsCheck; b.version > 0)
    j["bars_check"] = {{"version", b.version}, {"width", b.width},  {"height", b.height},
                       {"rows", b.depths.rows},  {"columns", b.depths.columns}};
  if (s.opacity != 100) j["opacity"] = s.opacity;
  if (s.legacyTvGamma.has_value()) j["tv_gamma"] = *s.legacyTvGamma;
  if (s.volume >= 0) j["volume"] = s.volume;
  if (s.audioTrimMs) j["audio_trim_ms"] = s.audioTrimMs;
  if (s.dialogueBoost) j["dialogue_boost"] = *s.dialogueBoost;
  if (s.reduceLoud) j["reduce_loud"] = *s.reduceLoud;
  if (s.greenScreen != GreenScreen()) {
    const GreenScreen& g = s.greenScreen;
    const KeySliders& k = g.green;
    json key = {{"on", g.on},         {"strength", k.strength}, {"softness", k.softness},
                {"spill", k.spill},   {"shrink", k.shrink}};
    if (g.source != KeySource::Automatic) key["background"] = static_cast<int>(g.source);
    if (g.source == KeySource::Picked) key["picked"] = colourJson(g.picked);
    // The colour key's sliders where they differ from its defaults.
    const KeySliders& c = g.colour;
    const KeySliders d = GreenScreen().colour;
    json colour = json::object();
    if (c.strength != d.strength) colour["strength"] = c.strength;
    if (c.softness != d.softness) colour["softness"] = c.softness;
    if (c.spill != d.spill) colour["spill"] = c.spill;
    if (c.shrink != d.shrink) colour["shrink"] = c.shrink;
    if (!colour.empty()) key["colour_key"] = colour;
    j["green_screen"] = key;
  }
  if (s.hasFocus) {
    const FocusSettings& f = s.focus;
    j["focus"] = {{"mode", static_cast<int>(f.mode)}, {"distance_cm", f.distanceCm},
                  {"baseline_mm", f.baselineMm},      {"min_cm", f.minCm},
                  {"max_cm", f.maxCm},                {"speed", f.speed},
                  {"sensitivity", f.sensitivity},     {"accuracy", f.accuracy},
                  {"pitch_deg", f.pitchDeg},          {"yaw_deg", f.yawDeg}};
  }
  if (s.hasScreen) {
    auto mm = [](float v) { return std::round(v * 1000.0) / 1000.0; };
    j["screen"] = {{"distance_m", mm(s.screen.distance)}, {"height_m", mm(s.screen.height)},
                   {"curve", mm(s.screen.curve)}};
  }
  return j.dump();
}

bool parseSettings(const std::string& text, VideoSettings& s) {
  const json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return false;
  s = VideoSettings{};
  if (const auto format = j.find("format"); format != j.end() && format->is_object()) {
    const int projection = number(*format, "projection", 0), stereo = number(*format, "stereo", 0),
              packing = number(*format, "packing", 0);
    if (projection >= 0 && projection < static_cast<int>(Projection::kCount) && stereo >= 0 &&
        stereo < static_cast<int>(StereoLayout::kCount) && packing >= 0 &&
        packing < static_cast<int>(Packing::kCount)) {
      s.hasFormat = true;
      s.format.projection = static_cast<Projection>(projection);
      s.format.stereo = static_cast<StereoLayout>(stereo);
      s.format.packing = static_cast<Packing>(packing);
    }
  }
  s.brightness = number(j, "brightness", 0);
  s.contrast = number(j, "contrast", 0);
  s.saturation = number(j, "saturation", 0);
  s.balance.warmth = std::clamp(number(j, "warmth", 0), -100, 100);
  s.balance.tint = std::clamp(number(j, "tint", 0), -100, 100);
  s.balance.exposure = std::clamp(number(j, "exposure", 0), -100, 100);
  s.zoom = number(j, "zoom", 1.0f);
  for (int a = 0; a < kViewAxes; ++a)
    s.viewpoint.set(static_cast<ViewAxis>(a), number(j, kViewpointKeys[a], 0.0f));
  if (const auto p = j.find("passthrough"); p != j.end() && p->is_boolean()) {
    s.passthrough = p->get<bool>();
    s.passthroughChosen = true;  // (older versions stored it only when on)
  }
  if (const auto g = j.find("green_check"); g != j.end() && g->is_object()) {
    s.greenCheckVersion = number(*g, "version", 0);
    s.greenScreenFound = flag(*g, "found");
  }
  if (const auto fill = j.find("fill_check"); fill != j.end() && fill->is_object()) {
    s.fillCheckVersion = number(*fill, "version", 0);
    s.fillFound = flag(*fill, "found") && colourField(*fill, "colour", s.fillColour);
  }
  if (const auto mask = j.find("packed_mask"); mask != j.end() && mask->is_boolean())
    s.packedMask = mask->get<bool>();
  if (const auto layers = j.find("mask_layers"); layers != j.end() && layers->is_object()) {
    s.maskLayersVersion = number(*layers, "version", 0);
    s.maskLayersFound = flag(*layers, "found");
  }
  if (const auto check = j.find("format_check"); check != j.end() && check->is_object()) {
    s.formatCheckVersion = number(*check, "version", 0);
    s.eyesAlike = flag(*check, "alike");
  }
  if (const auto bars = j.find("bars_check"); bars != j.end() && bars->is_object()) {
    BarsCheck& b = s.barsCheck;
    b.version = number(*bars, "version", 0);
    b.width = number(*bars, "width", 0);
    b.height = number(*bars, "height", 0);
    b.depths = {number(*bars, "rows", 0), number(*bars, "columns", 0)};
  }
  if (const auto hidden = j.find("second_layer_hidden"); hidden != j.end() && hidden->is_boolean())
    s.secondLayerHidden = hidden->get<bool>();
  s.opacity = std::clamp(number(j, "opacity", 100), 0, 100);
  if (const auto tv = j.find("tv_gamma"); tv != j.end() && tv->is_boolean())
    s.legacyTvGamma = tv->get<bool>();
  s.volume = number(j, "volume", -1);
  const auto timing = value_range::kAudioOffset;
  s.audioTrimMs = std::clamp(number(j, "audio_trim_ms", 0), timing.least, timing.most);
  const int boost = number(j, "dialogue_boost", -1);
  if (boost >= value_range::kDialogueBoost.least && boost <= value_range::kDialogueBoost.most)
    s.dialogueBoost = boost;
  if (const auto r = j.find("reduce_loud"); r != j.end() && r->is_boolean())
    s.reduceLoud = r->get<bool>();
  if (const auto key = j.find("green_screen"); key != j.end() && key->is_object()) {
    GreenScreen& g = s.greenScreen;
    g.on = flag(*key, "on");
    const int source = number(*key, "background", 0);
    if (source > 0 && source < static_cast<int>(KeySource::kCount))
      g.source = static_cast<KeySource>(source);
    if (g.source == KeySource::Picked && !colourField(*key, "picked", g.picked))
      g.source = KeySource::Automatic;
    auto sliders = [](const json& object, KeySliders& k) {
      k.strength = number(object, "strength", k.strength);
      k.softness = number(object, "softness", k.softness);
      k.spill = number(object, "spill", k.spill);
      k.shrink = number(object, "shrink", k.shrink);
    };
    sliders(*key, g.green);
    if (const auto c = key->find("colour_key"); c != key->end() && c->is_object())
      sliders(*c, g.colour);
  }
  if (const auto focus = j.find("focus"); focus != j.end() && focus->is_object()) {
    FocusSettings f;
    const int mode = number(*focus, "mode", static_cast<int>(f.mode));
    if (mode >= 0 && mode < static_cast<int>(FocusMode::kCount))
      f.mode = static_cast<FocusMode>(mode);
    f.distanceCm = number(*focus, "distance_cm", f.distanceCm);
    f.baselineMm = number(*focus, "baseline_mm", f.baselineMm);
    f.minCm = number(*focus, "min_cm", f.minCm);
    f.maxCm = number(*focus, "max_cm", f.maxCm);
    f.speed = number(*focus, "speed", f.speed);
    f.sensitivity = number(*focus, "sensitivity", f.sensitivity);
    f.accuracy = number(*focus, "accuracy", f.accuracy);
    f.pitchDeg = number(*focus, "pitch_deg", f.pitchDeg);
    f.yawDeg = number(*focus, "yaw_deg", f.yawDeg);
    // Through the videos.conf form, which keeps each value in its range.
    s.hasFocus = parseFocusToken(focusToken(f), s.focus);
  }
  if (const auto screen = j.find("screen"); screen != j.end() && screen->is_object()) {
    ScreenSize size;
    size.distance = number(*screen, "distance_m", size.distance);
    size.height = number(*screen, "height_m", size.height);
    size.curve = number(*screen, "curve", size.curve);
    s.hasScreen = true;
    s.screen = size.clamped();
  }
  return true;
}
