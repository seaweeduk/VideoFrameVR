// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "sidebar_preferences.h"

#include "app_dirs.h"
#include "file_util.h"

#include <glib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace {

std::filesystem::path file() { return configDir() / "sidebar.conf"; }

// One order or hide record per line. Encode both fields so even a server id
// containing tabs or newlines stays within its own record.
std::string encode(const std::string& id) {
  auto* text = g_base64_encode(reinterpret_cast<const guchar*>(id.data()), id.size());
  std::string encoded(text);
  g_free(text);
  return encoded;
}

std::string decode(const std::string& text) {
  gsize size;
  auto* bytes = g_base64_decode(text.c_str(), &size);
  std::string id(reinterpret_cast<const char*>(bytes), size);
  g_free(bytes);
  if (encode(id) != text) return {};  // The decoder skips invalid characters.
  return id;
}

}  // namespace

SidebarPreferences::SidebarPreferences() {
  std::ifstream in(file());
  std::map<std::string, std::set<std::string>> ordered;
  for (std::string line; std::getline(in, line);) {
    std::istringstream fields(line);
    std::string kind, list, row, extra;
    if (!(fields >> kind >> list >> row) || fields >> extra) continue;
    const auto scope = decode(list), id = decode(row);
    if (scope.empty() || id.empty()) continue;
    if (kind == "hide") lists_[scope].hidden.insert(id);
    if (kind == "order" && ordered[scope].insert(id).second) lists_[scope].order.push_back(id);
  }
}

bool SidebarPreferences::hidden(const std::string& scope, const std::string& id) const {
  const auto it = lists_.find(scope);
  return it != lists_.end() && it->second.hidden.count(id);
}

std::vector<std::string> SidebarPreferences::order(const std::string& scope,
                                                  const std::vector<std::string>& defaults) const {
  // Each saved id starts a run of new ids that follow it in the defaults.
  // A run before the first known id stays at the front.
  std::unordered_map<std::string_view, size_t> rank;
  if (const auto it = lists_.find(scope); it != lists_.end()) {
    const auto& saved = it->second.order;
    for (size_t i = 0; i < saved.size(); ++i) rank.emplace(saved[i], i + 1);
  }
  std::vector<std::vector<std::string_view>> runs(rank.size() + 1);
  std::unordered_set<std::string_view> seen;
  size_t run = 0;
  for (const auto& id : defaults) {
    if (id.empty() || !seen.insert(id).second) continue;
    if (const auto it = rank.find(id); it != rank.end()) run = it->second;
    runs[run].push_back(id);
  }
  std::vector<std::string> result;
  result.reserve(seen.size());
  for (const auto& ids : runs)
    for (auto id : ids) result.emplace_back(id);
  return result;
}

void SidebarPreferences::setHidden(const std::string& scope, const std::string& id, bool hide) {
  if (scope.empty() || id.empty() || hidden(scope, id) == hide) return;
  auto& hiddenIds = lists_[scope].hidden;
  if (hide) hiddenIds.insert(id);
  else hiddenIds.erase(id);
  save();
}

void SidebarPreferences::move(const std::string& scope, const std::vector<std::string>& arranged,
                              const std::string& id, int by) {
  if (scope.empty() || (by != -1 && by != 1)) return;
  auto current = order(scope, arranged);
  const auto at = std::find(current.begin(), current.end(), id);
  if (at == current.end() || (by < 0 && at == current.begin()) || at + by == current.end()) return;
  std::iter_swap(at, at + by);

  // Fill only slots belonging to current rows. Absent rows keep their slots,
  // and any extra rows extend the saved order.
  auto& saved = lists_[scope].order;
  const std::unordered_set<std::string_view> present(current.begin(), current.end());
  auto next = current.begin();
  for (auto& slot : saved)
    if (present.count(slot)) slot = *next++;
  saved.insert(saved.end(), next, current.end());
  save();
}

void SidebarPreferences::reset(const std::string& scope) {
  if (lists_.erase(scope)) save();
}

void SidebarPreferences::forget(const std::string& scope, const std::string& id) {
  const auto it = lists_.find(scope);
  if (it == lists_.end()) return;
  auto& list = it->second;
  const auto at = std::find(list.order.begin(), list.order.end(), id);
  if (!list.hidden.erase(id) && at == list.order.end()) return;
  if (at != list.order.end()) list.order.erase(at);
  save();
}

void SidebarPreferences::save() const {
  queueConfigWork([lists = lists_] {
    std::string text;
    for (const auto& [scope, list] : lists) {
      const auto key = encode(scope) + ' ';
      for (const auto& id : list.order) text += "order " + key + encode(id) + '\n';
      for (const auto& id : list.hidden) text += "hide " + key + encode(id) + '\n';
    }
    const auto path = file();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    replaceFile(path, text, true);
  });
}
