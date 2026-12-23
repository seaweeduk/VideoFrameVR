// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

enum class SponsorCategory {
  Sponsor, SelfPromo, Interaction, Highlight, ExclusiveAccess, Intro, Outro, Preview, Hook, Filler,
  MusicOfftopic, Count
};
enum class SponsorChoice { Automatic, Floating, Bar, Show, Off };

struct SponsorCategoryInfo {
  const char* name;  // SponsorBlock and settings.conf
  uint32_t color;
  SponsorChoice initial;
};

inline constexpr SponsorCategoryInfo kSponsorCategories[] = {
    {"sponsor",          0x00d400, SponsorChoice::Automatic},
    {"selfpromo",        0xffff00, SponsorChoice::Off},
    {"interaction",      0xcc00ff, SponsorChoice::Off},
    {"poi_highlight",    0xff1684, SponsorChoice::Floating},
    {"exclusive_access", 0x008a5c, SponsorChoice::Show},
    {"intro",            0x00ffff, SponsorChoice::Off},
    {"outro",            0x0202ed, SponsorChoice::Off},
    {"preview",          0x008fd6, SponsorChoice::Off},
    {"hook",             0x395699, SponsorChoice::Off},
    {"filler",           0x7300ff, SponsorChoice::Off},
    {"music_offtopic",   0xff9900, SponsorChoice::Off},
};
static_assert(std::size(kSponsorCategories) == static_cast<int>(SponsorCategory::Count));

constexpr const SponsorCategoryInfo& sponsorCategory(SponsorCategory category) {
  return kSponsorCategories[static_cast<int>(category)];
}

inline std::optional<SponsorCategory> sponsorCategoryNamed(std::string_view name) {
  for (int i = 0; i < static_cast<int>(SponsorCategory::Count); ++i)
    if (name == kSponsorCategories[i].name) return static_cast<SponsorCategory>(i);
  return {};
}

constexpr bool sponsorInterval(SponsorCategory category) {
  return category != SponsorCategory::Highlight && category != SponsorCategory::ExclusiveAccess;
}

constexpr bool sponsorAllows(SponsorCategory category, SponsorChoice choice) {
  if (category < SponsorCategory::Sponsor || category >= SponsorCategory::Count) return false;
  if (choice < SponsorChoice::Automatic || choice > SponsorChoice::Off) return false;
  return sponsorInterval(category) || choice == SponsorChoice::Show || choice == SponsorChoice::Off ||
         (category == SponsorCategory::Highlight && choice == SponsorChoice::Floating);
}

struct SponsorSettings {
  bool enabled = false;

  SponsorSettings() { reset(); }
  void reset() {
    for (std::size_t i = 0; i < choices_.size(); ++i) choices_[i] = kSponsorCategories[i].initial;
  }
  SponsorChoice choice(SponsorCategory category) const { return choices_[static_cast<int>(category)]; }
  void set(SponsorCategory category, SponsorChoice choice) {
    if (sponsorAllows(category, choice)) choices_[static_cast<int>(category)] = choice;
  }
  bool operator==(const SponsorSettings& o) const { return enabled == o.enabled && choices_ == o.choices_; }

 private:
  std::array<SponsorChoice, std::size(kSponsorCategories)> choices_;
};

struct SponsorMark {
  SponsorCategory category;
  double begin, end;
};
