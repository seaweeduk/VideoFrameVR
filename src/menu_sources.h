// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_internal.h"

// One section of the sidebar. The editor sees the same rows, including hidden ones.
struct Menu::Impl::NavSource {
  enum class Detail { None, Places, Libraries, Sources, Shortcuts };
  struct Row {
    std::string id, label;
    Icon icon = Icon::None;
    bool selected = false;
    std::function<void()> open;
    std::string thumbPath;
    bool hidden = false;
  };
  std::string id, title;
  Icon icon;
  Row home;
  std::vector<Row> children;
  Detail detail = Detail::None;
  bool hidden = false;
  std::optional<std::string> initial;  // child to open on the first visit when folded
  std::string emptyNote;

  const Row* selected() const;
  const Row& folded(const Navigation& nav) const;
};
