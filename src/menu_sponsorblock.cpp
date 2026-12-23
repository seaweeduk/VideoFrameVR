// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"

#include "sponsorblock.h"

namespace {

using Category = SponsorCategory;
using Choice = SponsorChoice;
constexpr Choice kChoices[] = {Choice::Automatic, Choice::Floating, Choice::Bar, Choice::Show, Choice::Off};
constexpr double kStep = 100, kHeading = kStep - kit::kSpace;
constexpr double kSelectPad = 76;  // the caret and space around it

const char* choiceLabel(const Strings& t, Category category, Choice choice) {
  switch (choice) {
    case Choice::Automatic: return t.skipAutomatic;
    case Choice::Floating: return category == Category::Highlight ? t.sponsorBlock.askOnLoad : t.skipFloating;
    case Choice::Bar: return t.skipBar;
    case Choice::Show: return category == Category::ExclusiveAccess ? t.sponsorBlock.showLabel : t.sponsorBlock.showInBar;
    case Choice::Off: return t.off;
  }
  return "";
}

}  // namespace

// Relay's choices sit at the right end of the row. The Twitch button
// follows its value; the category buttons share a width across both columns.
Menu::Impl::Button& Menu::Impl::playbackChoice(GroupLayout& group, const char* label, const char* value,
                                                double width, std::optional<Category> category) {
  const auto box = group.room(kStep - kit::kSpaceTight);
  const double x = box.x + kit::kSpaceEdge;
  double right = box.x + box.w - kit::kSpaceEdge;
  const double dot = category ? kit::kSpaceWide : 0;
  double w = right - width - kit::kSpace - x - dot, h = kStep;
  const bool wrap = textWidth(label, kit::kRowSize, false) > w;
  if (wrap) twoLines(label, w, kit::kRowSize, w, h);
  Button& name = addLabel(x, box.y + (kStep - h) / 2, w + dot, h, label, kit::kRowSize, false, wrap ? 2 : 1);
  if (category) {
    name.swatchColour = sponsorCategory(*category).color;
    name.on = view_.sponsorBlock.choice(*category) != Choice::Off;
  }
  const auto list = category ? Dropdown::SponsorBlock : Dropdown::TwitchMuted;
  auto& b = headerButton(right, value, [this, list, category] {
    if (category) settingsPages_.sponsorList = *category;
    openList_.toggle(list);
    return MenuCommand{};
  });
  b.x += b.w - width;
  b.w = width;
  b.y = box.y + (kStep - b.h) / 2;
  b.part = PartKind::Select;
  b.opens = list;
  b.latched = openList_.is(list) && (!category || settingsPages_.sponsorList == *category);
  return b;
}

void Menu::Impl::layoutRelayPlayback(GroupLayout& group) {
  const auto& t = text();
  group.dividedRows(kHeading, kStep);
  const auto mode = view_.twitchMuted;
  const auto* value = skipModeLabel(mode);
  auto& opener = playbackChoice(group, t.twitchMuted, value, textWidth(value, kit::kRowSize, false) + kSelectPad);
  if (mode == SkipMode::Floating) opener.tooltip = t.skipFloatingHint;
  if (opener.latched)
    addDropdownBelow(opener, skipModeOptions(mode, MenuCommand::SetTwitchMuted), ListPlacement::SingleRight);

  const auto box = group.room(kStep - kit::kSpaceTight);
  double right = box.x + box.w - kit::kSpaceEdge;
  auto& manage = headerButton(right, t.movieTv.manage, [this] {
    settingsPages_.panel = SettingsPanel::SponsorBlock;
    pageScroll_ = 0;
    return MenuCommand{};
  });
  manage.y = box.y + (kStep - manage.h) / 2;
  const bool on = view_.sponsorBlock.enabled;
  const char* state = on ? t.on : t.off;
  const double width = textWidth(state, kit::kWellSize, false) + (on ? 24 : 0) + 4;
  right -= kit::kSpaceTight + width;
  auto& status = addLabel(right, box.y, width, kStep, state, kit::kWellSize, !on);
  if (on) status.lamp = static_cast<int>(Lamp::Ok);
  const double x = box.x + kit::kSpaceEdge;
  addLabel(x, box.y, right - kit::kSpace - x, kStep, t.sponsorBlock.title, kit::kRowSize);
}

void Menu::Impl::layoutSponsorBlock(PageLayout& page) {
  const auto& t = text();
  const auto& s = t.sponsorBlock;
  const auto& settings = view_.sponsorBlock;
  const double x = PageLayout::columnX(0), y = pageTop_ + PageLayout::kTop;
  constexpr double full = kContentRight - kContentLeft;
  constexpr double column = (full - kit::kSpace) / 2;
  constexpr double head = 136;
  auto header = page.groupAt(0, x, y, full, s.title);
  header.room(head - kit::kGroupTitle - kit::kSpaceTight);
  groups_.back().titleH = 96;
  const char* state = settings.enabled ? t.on : t.off;
  const double sw = switchWidth(state);
  addSwitch(x + full - sw - kit::kSpace, y + (head - kit::kRowH) / 2, sw, kit::kRowH,
            state, settings.enabled, command(MenuCommand::ToggleSponsorBlock)).dimInk = true;
  addLabel(x + kit::kTextInset, y + 74, full - sw - 2 * kit::kTextInset, 38, s.explanation, 23, true);

  double width = 316;
  for (const auto* value : {t.skipAutomatic, t.skipFloating, t.skipBar, s.showInBar, s.askOnLoad, s.showLabel, t.off})
    width = std::max(width, textWidth(value, kit::kRowSize, false) + kSelectPad);
  auto rows = [&](GroupLayout& group, Category first, Category end) {
    group.dividedRows(kHeading, kStep);
    for (int i = static_cast<int>(first); i < static_cast<int>(end); ++i) {
      const auto category = static_cast<Category>(i);
      const auto current = settings.choice(category);
      auto& opener = playbackChoice(group, s.category(category), choiceLabel(t, category, current), width, category);
      if (current == Choice::Floating && sponsorInterval(category)) opener.tooltip = t.skipFloatingHint;
      if (!opener.latched) continue;
      std::vector<Button> entries;
      for (const auto choice : kChoices) {
        if (!sponsorAllows(category, choice)) continue;
        auto pick = [this, category, choice, current] {
          openList_.close();
          if (choice == current) return MenuCommand{};
          return MenuCommand{MenuCommand::SetSponsorBlock, 0, sponsorCategory(category).name, static_cast<int>(choice)};
        };
        auto b = textButton(choiceLabel(t, category, choice), Icon::None, pick, choice == current);
        if (choice == Choice::Floating && sponsorInterval(category)) b.tooltip = t.skipFloatingHint;
        entries.push_back(std::move(b));
      }
      addDropdownBelow(opener, std::move(entries), ListPlacement::SingleRight);
    }
  };
  const double top = page.bottom(0) + kit::kSpace;
  auto promotions = page.groupAt(0, x, top, column, s.promotions);
  rows(promotions, Category::Sponsor, Category::Highlight);
  auto labels = page.groupAt(0, x, page.bottom(0) + kit::kSpace, column, s.highlights);
  rows(labels, Category::Highlight, Category::Intro);
  auto sections = page.groupAt(1, x + column + kit::kSpace, top, column, s.sections);
  rows(sections, Category::Intro, Category::Count);

  const double bottom = page.bottom(1) + kit::kSpaceEdge;
  double right = x + full - kit::kSpaceTight;
  headerButton(right, t.done, [this] {
    settingsPages_.panel = SettingsPanel::Sections;
    return MenuCommand{};
  }, true).y = bottom;
  auto& reset = headerButton(right, s.restore, command(MenuCommand::ResetSponsorBlock));
  reset.y = bottom;
  reset.bare = reset.on = true;
  addLabel(x + kit::kSpaceTight, bottom, right - x - kit::kSpace, reset.h, settings.enabled ? s.seekBack : s.offHint,
           kit::kNoteSize, true);
}
