// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

// One list for the sections, one per section id for its shortcuts. Places
// keeps the file explorer's shortcuts. All keys are stable ids, never labels.
class SidebarPreferences {
 public:
  static constexpr const char* kSections = "@sections";

  SidebarPreferences();
  bool hidden(const std::string& scope, const std::string& id) const;
  // Only ids present now, including hidden ones. New ids follow their
  // predecessor in the default order.
  std::vector<std::string> order(const std::string& scope, const std::vector<std::string>& defaults) const;
  void setHidden(const std::string& scope, const std::string& id, bool hidden);
  // One step (-1 up, 1 down) in the whole arranged list, across page breaks.
  void move(const std::string& scope, const std::vector<std::string>& arranged,
            const std::string& id, int by);
  void reset(const std::string& scope);
  // For a pin removed for good. An unavailable row keeps its preferences.
  void forget(const std::string& scope, const std::string& id);

 private:
  struct List {
    std::vector<std::string> order;
    std::set<std::string> hidden;
  };
  std::map<std::string, List> lists_;
  void save() const;
};
