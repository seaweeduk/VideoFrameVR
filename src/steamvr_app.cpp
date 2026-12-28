// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "steamvr_app.h"

#include "app_dirs.h"
#include "file_util.h"
#include "openvr_paths.h"
#include "platform.h"

#include <glib.h>
#include <nlohmann/json.hpp>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

bool isId(const char* id) {
  return id && *id && std::strcmp(id, "0") != 0 &&
         std::all_of(id, id + std::strlen(id), [](char c) { return c >= '0' && c <= '9'; });
}

// Whether the manifest is among those SteamVR reads when it starts.
bool listed(const fs::path& manifest) {
  for (const std::string& dir : openvr_paths::registered("config")) {
    const json config = openvr_paths::readJson(fs::path(dir) / "appconfig.json");
    if (!config.contains("manifest_paths")) continue;
    const json& paths = config["manifest_paths"];
    if (std::find(paths.begin(), paths.end(), manifest.string()) != paths.end()) return true;
  }
  return false;
}

}  // namespace

namespace steamvr_app {

std::string key() {
  const char* id = std::getenv("SteamAppId");
  if (!kStandaloneHeadset || !isId(id) || access(kVrcmd, X_OK) != 0) return {};
  return std::string("steam.app.") + id;
}

void registerWithSteamVr() {
  const std::string appKey = key();
  const char* game = std::getenv("SteamGameId");
  if (appKey.empty() || !isId(game)) return;
  const json app = {{"app_key", appKey},
                    {"launch_type", "url"},
                    {"url", std::string("steam://rungameid/") + game},
                    {"strings", {{"en_us", {{"name", kAppTitle}}}}}};
  const json manifest = {{"source", kAppName}, {"applications", json::array({app})}};
  // In the cache, which uninstalling removes: SteamVR forgets an app whose
  // manifest is gone.
  const fs::path path = cacheDir() / "steamvr.vrmanifest";
  if (openvr_paths::readJson(path) == manifest && listed(path)) return;
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (!replaceFile(path, manifest.dump(2)))
    std::fprintf(stderr, "SteamVR: can't write %s\n", path.c_str());
  else if (vrcmd({"--appmanifest", path.string()}))
    std::printf("SteamVR: registered the app as %s\n", appKey.c_str());
}

bool vrcmd(std::vector<std::string> args, std::string* output) {
  // With its own libraries, not the app's.
  gchar** env = g_get_environ();
  env = g_environ_unsetenv(env, "LD_PRELOAD");
  // With Steam's app id, vrcmd would first wait for SteamVR to know the app.
  env = g_environ_unsetenv(env, "SteamAppId");
  env = g_environ_setenv(env, "LD_LIBRARY_PATH", kVrcmdDir, TRUE);
  args.insert(args.begin(), kVrcmd);
  std::vector<gchar*> argv;
  for (std::string& arg : args) argv.push_back(arg.data());
  argv.push_back(nullptr);
  const auto flags = static_cast<GSpawnFlags>(
      G_SPAWN_STDERR_TO_DEV_NULL | (output ? G_SPAWN_DEFAULT : G_SPAWN_STDOUT_TO_DEV_NULL));
  gchar* out = nullptr;
  gint status = 0;
  GError* error = nullptr;
  const bool ok = g_spawn_sync(nullptr, argv.data(), env, flags, nullptr, nullptr, output ? &out : nullptr,
                               nullptr, &status, &error) &&
                  g_spawn_check_wait_status(status, &error);
  if (!ok) std::fprintf(stderr, "SteamVR: vrcmd failed: %s\n", error->message);
  if (output && out) *output = out;
  g_free(out);
  g_clear_error(&error);
  g_strfreev(env);
  return ok;
}

}  // namespace steamvr_app
