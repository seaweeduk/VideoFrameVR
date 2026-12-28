// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "refresh_rate.h"

#include "steamvr_app.h"

#include <cmath>
#include <cstdlib>
#include <string>

namespace {

std::string settingKey() { return steamvr_app::key() + ".preferredRefreshRate"; }

}  // namespace

bool appRefreshRateAvailable() { return !steamvr_app::key().empty(); }

int readAppRefreshRate() {
  std::string out;
  if (!steamvr_app::vrcmd({"--settings-float", settingKey()}, &out)) return 0;
  // "<key>=120.000000"; nothing when the app has none.
  const size_t equals = out.find('=');
  return equals == std::string::npos ? 0 : static_cast<int>(std::lround(std::atof(out.c_str() + equals + 1)));
}

void writeAppRefreshRate(int hz) {
  steamvr_app::vrcmd({"--set-settings-float", settingKey(), std::to_string(hz)});
}
