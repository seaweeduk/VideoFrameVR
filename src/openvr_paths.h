// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <vector>

// Where SteamVR is and keeps its settings, as OpenVR registers them
// (openvrpaths.vrpath), and reading SteamVR's JSON files.
namespace openvr_paths {

// A SteamVR JSON file; discarded (not an object) if missing or not JSON.
// SteamVR's may have comments.
nlohmann::json readJson(const std::filesystem::path& path);

// The entries of one of the registry's lists ("runtime": SteamVR's folders,
// "config": its settings' folders, the one in use first), in
// $XDG_CONFIG_HOME's registry, then $HOME/.config's.
std::vector<std::string> registered(const char* list);

}  // namespace openvr_paths
