// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

struct VideoSettings;

// Per-video settings as JSON, with only what differs from the defaults (so
// later defaults apply to the rest). "{}" means the defaults were chosen,
// unlike no settings at all, after which videos.conf may still have some.
// The enums are stored by number: new values go at the end (video_format.h).
std::string settingsJson(const VideoSettings& s);
// False (and `s` as it was) if `text` is no JSON object.
bool parseSettings(const std::string& text, VideoSettings& s);
