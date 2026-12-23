// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_parts.h"

// The saved list and picker occupy the full page until a server is selected.
// Providers supply the visible rows and the contents of the detail panel.
struct Menu::Impl::ServerSettings {
  static constexpr double kButton = 56, kInset = 24;
  using Saved = std::variant<const StashSettings*, const MovieTvView::Server*>;
  static GroupLayout picker(Impl& m, PageLayout& page, bool first);
  static GroupLayout list(Impl& m, PageLayout& page, const std::vector<Saved>& rows, size_t connected,
                          std::optional<size_t> selected, const StashSettingsShown& shown);
  static Action manage(Impl& m, MediaServersPage::Selection id, const std::string& name);
  static void row(Impl& m, GroupLayout& group, Icon icon, const std::string& name, const std::string& detail,
                  ServerLamp lamp, bool selected, const std::vector<Action>& actions);

  static GroupLayout details(Impl& m, PageLayout& page, const std::string& title, const Action& action = {});
  static void beginRow(Impl& m, GroupLayout& group);
  static void toggle(Impl& m, GroupLayout& group, const std::string& label, bool on,
                     std::function<MenuCommand()> change);
  static void linkRow(Impl& m, GroupLayout& group, Icon icon, const std::string& label,
                      const std::string& detail, const Action& action);
  static void actions(Impl& m, GroupLayout& group, const std::vector<Action>& buttons);
  static void footer(Impl& m, GroupLayout& group, const MediaServersPage::Selection& id);

 private:
  static GroupLayout panel(Impl& m, PageLayout& page, int column, const std::string& title,
                           const Action& action, const std::string& note);
  static void rule(Impl& m, const GroupLayout::Box& box);
  static Button& button(Impl& m, const Action& action, double right, double cy, double limit, Icon icon = Icon::None);
  static std::function<MenuCommand()> back(Impl& m, size_t page);
};
