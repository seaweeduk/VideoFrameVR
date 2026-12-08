#include "focus_settings.h"

#include "value_ranges.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <sstream>
#include <vector>

namespace {

// Each button changes one stored unit, matching the slider's precision.
struct Range {
  ValueRange range;
  int clamp(int value) const { return std::clamp(value, range.least, range.most); }
  int next(int value, int direction) const { return clamp(value + direction); }
};
constexpr Range kDistance{value_range::kFocusDistance}, kRange{value_range::kFocusRange},
    kSpeed{value_range::kFocusSpeed}, kSensitivity{value_range::kFocusSensitivity},
    kAccuracy{value_range::kFocusAccuracy}, kBaseline{value_range::kFocusBaseline},
    kOffset{value_range::kFocusOffset}, kIpd{value_range::kIpd};

// FocusSettings' numbers after its mode, in the order of the focus2= token,
// with their focus2_* key, the control that changes them and their range.
struct Field {
  int FocusSettings::*member;
  const char* key;
  FocusControl control;
  Range range;
};
constexpr Field kFields[] = {
    {&FocusSettings::distanceCm, "distance_cm", FocusControl::Distance, kDistance},
    {&FocusSettings::baselineMm, "camera_mm", FocusControl::Baseline, kBaseline},
    {&FocusSettings::minCm, "min_cm", FocusControl::MinDistance, kRange},
    {&FocusSettings::maxCm, "max_cm", FocusControl::MaxDistance, kRange},
    {&FocusSettings::speed, "speed", FocusControl::Transition, kSpeed},
    {&FocusSettings::sensitivity, "sensitivity", FocusControl::Sensitivity, kSensitivity},
    {&FocusSettings::accuracy, "accuracy", FocusControl::Accuracy, kAccuracy},
    {&FocusSettings::pitchDeg, "pitch", FocusControl::Pitch, kOffset},
    {&FocusSettings::yawDeg, "yaw", FocusControl::Yaw, kOffset},
};

const Field* fieldFor(FocusControl control) {
  for (const Field& field : kFields)
    if (field.control == control) return &field;
  return nullptr;
}

const Field* fieldNamed(const std::string& key) {
  for (const Field& field : kFields)
    if (key == field.key) return &field;
  return nullptr;
}

const char* modeName(FocusMode m) {
  return m == FocusMode::Manual ? "manual" : m == FocusMode::Automatic ? "auto" : "off";
}

FocusMode modeFromName(const std::string& s) {
  return s == "manual" ? FocusMode::Manual : s == "off" ? FocusMode::Off : FocusMode::Automatic;
}

// Every field brought into its range, Nearest below Farthest.
FocusSettings sanitized(FocusSettings f) {
  f.mode = static_cast<FocusMode>(
      std::clamp(static_cast<int>(f.mode), 0, static_cast<int>(FocusMode::kCount) - 1));
  for (const Field& field : kFields) f.*field.member = field.range.clamp(f.*field.member);
  if (f.minCm >= f.maxCm) f.maxCm = kRange.next(f.minCm, 1);
  if (f.minCm >= f.maxCm) f.minCm = kRange.next(f.maxCm, -1);
  return f;
}

// The first version's fields (mode, distance, baseline, min, max, transition
// 0..100, sensitivity 0..100, accuracy 0..2, pitch, yaw; -1 = absent). Its
// defaults were written for every video and into settings.conf whether
// chosen or not, so they become today's defaults; other values keep their
// meaning in the new units.
FocusSettings fromFirstVersion(const int v[10]) {
  FocusSettings f;
  auto set = [&](int i, int oldDefault, int& field, int value) {
    if (v[i] != -1 && v[i] != oldDefault) field = value;
  };
  // Off was the old default: Automatic now. Manual stays manual.
  if (v[0] == static_cast<int>(FocusMode::Manual) || v[0] == static_cast<int>(FocusMode::Automatic))
    f.mode = static_cast<FocusMode>(v[0]);
  set(1, 150, f.distanceCm, v[1]);
  set(2, 64, f.baselineMm, v[2]);
  set(3, 30, f.minCm, v[3]);
  set(4, 1000, f.maxCm, v[4]);
  // The old glide was 0.5 × 32^(t/100) per second (in 1/distance); now 4 × speed.
  set(5, 50, f.speed,
      static_cast<int>(std::lround(100 * 0.5 * std::pow(32.0, v[5] / 100.0) / 4)));
  set(6, 50, f.sensitivity, 50 + v[6] * 3 / 2);
  const int accuracies[] = {4, 8, 16};
  if (v[7] >= 0 && v[7] <= 2) f.accuracy = accuracies[v[7]];
  if (v[8] != -1) f.pitchDeg = v[8];
  if (v[9] != -1) f.yawDeg = v[9];
  return sanitized(f);
}

std::vector<int> numbers(const std::string& list) {
  std::vector<int> values;
  std::istringstream in(list);
  std::string part;
  while (std::getline(in, part, ',')) values.push_back(std::atoi(part.c_str()));
  return values;
}

}  // namespace

int nextFocusStep(FocusControl control, int value, int direction) {
  if (control == FocusControl::Ipd) return kIpd.next(value, direction);
  const Field* field = fieldFor(control);
  return field ? field->range.next(value, direction) : value + direction;
}

bool applyFocusControl(FocusControl control, double value, bool& videoOwn, FocusSettings& video,
                       FocusSettings& defaults, FocusPreferences& preferences) {
  const FocusSettings current = videoOwn ? video : defaults;
  const int v = static_cast<int>(std::lround(value));
  switch (control) {
    case FocusControl::MakeDefault:
      defaults = current;
      return true;
    case FocusControl::UseDefault:
      videoOwn = false;
      return false;
    case FocusControl::Enabled:
      preferences.enabled = v != 0;
      return true;
    case FocusControl::ShowTarget:
      preferences.showTarget = v != 0;
      return true;
    case FocusControl::Target:
      preferences.eyeTracking = v != 0;
      return true;
    case FocusControl::GazeCorrect:
      preferences.gazeCorrect = v != 0;
      return true;
    case FocusControl::AutoIpd:
      preferences.autoIpd = v != 0;
      return true;
    case FocusControl::Ipd:  // a value of its own: no longer the headset's
      preferences.ipdTenthMm = kIpd.clamp(v);
      preferences.autoIpd = false;
      return true;
    default:
      break;
  }
  FocusSettings f = current;
  switch (control) {
    case FocusControl::Mode: f.mode = static_cast<FocusMode>(v); break;
    case FocusControl::MinDistance:
      f.minCm = kRange.clamp(v);
      if (f.minCm >= f.maxCm) f.maxCm = kRange.next(f.minCm, 1);
      break;
    case FocusControl::MaxDistance:
      f.maxCm = kRange.clamp(v);
      if (f.minCm >= f.maxCm) f.minCm = kRange.next(f.maxCm, -1);
      break;
    default:
      if (const Field* field = fieldFor(control)) f.*field->member = v;
      break;
  }
  video = sanitized(f);
  videoOwn = true;
  return false;
}

std::string focusToken(const FocusSettings& f) {
  std::ostringstream out;
  out << "focus2=" << static_cast<int>(f.mode);
  for (const Field& field : kFields) out << ',' << f.*field.member;
  return out.str();
}

// Fields missing at the end keep their defaults.
bool parseFocusToken(const std::string& token, FocusSettings& f) {
  if (token.rfind("focus2=", 0) == 0) {
    const std::vector<int> v = numbers(token.substr(7));
    FocusSettings s;
    for (size_t i = 0; i < v.size() && i <= std::size(kFields); ++i) {
      if (i == 0) s.mode = static_cast<FocusMode>(v[0]);
      else s.*kFields[i - 1].member = v[i];
    }
    f = sanitized(s);
    return true;
  }
  if (token.rfind("focus=", 0) == 0) {
    int old[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    const std::vector<int> v = numbers(token.substr(6));
    std::copy_n(v.begin(), std::min<size_t>(v.size(), 10), old);
    f = fromFirstVersion(old);
    // Only the old defaults: the video follows today's defaults.
    return f != FocusSettings{};
  }
  return false;
}

bool FocusSettingsReader::read(const std::string& key, const std::string& value) {
  const int v = std::atoi(value.c_str());
  if (key == "focus_enabled") {
    preferences_.enabled = value != "0";
    enabledSeen_ = true;
    return true;
  }
  // The marker's switch, and the gaze dot's that it took over: on if either was.
  if (key == "focus_diagnostics" || key == "focus_gaze_dot") {
    preferences_.showTarget = preferences_.showTarget || value == "1";
    return true;
  }
  if (key == "focus_target") {
    preferences_.eyeTracking = value == "eyes";
    return true;
  }
  if (key == "gaze_correction") {
    preferences_.gazeCorrect = value != "0";
    return true;
  }
  if (key == "user_ipd_auto") {
    preferences_.autoIpd = value != "0";
    return true;
  }
  if (key == "user_ipd_tenth_mm") {
    preferences_.ipdTenthMm = kIpd.clamp(v);
    return true;
  }
  if (key.rfind("focus2_", 0) == 0) {
    const std::string k = key.substr(7);
    if (k == "mode") current_.mode = modeFromName(value);
    else if (const Field* field = fieldNamed(k)) current_.*field->member = v;
    else return false;
    currentSeen_ = true;
    return true;
  }
  static const char* kOldKeys[] = {"focus_mode",       "focus_distance_cm", "camera_baseline_mm",
                                   "focus_min_cm",     "focus_max_cm",      "focus_transition",
                                   "focus_sensitivity", "focus_accuracy",    "focus_pitch",
                                   "focus_yaw"};
  for (int i = 0; i < 10; ++i) {
    if (key != kOldKeys[i]) continue;
    old_[i] = i == 0 ? (value == "manual" ? 1 : value == "auto" ? 2 : 0) : v;
    oldSeen_ = true;
    return true;
  }
  return false;
}

void FocusSettingsReader::finish(FocusSettings& f, FocusPreferences& p) const {
  f = currentSeen_ ? sanitized(current_) : oldSeen_ ? fromFirstVersion(old_) : FocusSettings{};
  p = preferences_;
  // Before the switch, a default of Off was how it was turned off for all videos.
  if (!enabledSeen_ && f.mode == FocusMode::Off) {
    p.enabled = false;
    f.mode = FocusSettings{}.mode;
  }
}

std::string focusSettingLines(const FocusSettings& f, const FocusPreferences& p) {
  std::ostringstream out;
  out << "focus2_mode=" << modeName(f.mode);
  for (const Field& field : kFields) out << "\nfocus2_" << field.key << '=' << f.*field.member;
  out << "\nfocus_enabled=" << (p.enabled ? 1 : 0)
      << "\nfocus_diagnostics=" << (p.showTarget ? 1 : 0)
      << "\nfocus_target=" << (p.eyeTracking ? "eyes" : "head")
      << "\ngaze_correction=" << (p.gazeCorrect ? 1 : 0)
      << "\nuser_ipd_auto=" << (p.autoIpd ? 1 : 0) << "\nuser_ipd_tenth_mm=" << p.ipdTenthMm
      << "\n";
  return out.str();
}
