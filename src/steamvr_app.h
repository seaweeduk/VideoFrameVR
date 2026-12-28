// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>
#include <vector>

// How SteamVR on the Frame knows this app: by the id Steam gives it.
namespace steamvr_app {

// steam.app.<SteamAppId>; empty if it isn't there: not on the Frame, not
// started from Steam, or without SteamVR's vrcmd.
std::string key();

// Registers the app with SteamVR unless it is already, before the OpenXR
// instance: SteamVR on the Frame skips what Steam registers for a non-Steam
// app, and then waits for it when the app connects. If this fails, it still does.
void registerWithSteamVr();

// Runs SteamVR's vrcmd and waits for it; false if it failed.
// `output`: what it prints, else that is dropped.
bool vrcmd(std::vector<std::string> args, std::string* output = nullptr);

}  // namespace steamvr_app
