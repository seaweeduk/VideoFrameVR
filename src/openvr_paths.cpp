// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "openvr_paths.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace openvr_paths {

namespace fs = std::filesystem;
using json = nlohmann::json;

json readJson(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return json::parse(text.str(), nullptr, false, true);
}

std::vector<std::string> registered(const char* list) {
  std::vector<std::string> entries;
  for (const auto& [variable, under] : {std::pair{"XDG_CONFIG_HOME", ""}, {"HOME", ".config"}}) {
    const char* dir = std::getenv(variable);
    if (!dir || !*dir) continue;
    const json paths = readJson(fs::path(dir) / under / "openvr/openvrpaths.vrpath");
    if (!paths.is_object() || !paths.contains(list) || !paths[list].is_array()) continue;
    for (const json& entry : paths[list])
      if (entry.is_string()) entries.push_back(entry.get<std::string>());
  }
  return entries;
}

}  // namespace openvr_paths
