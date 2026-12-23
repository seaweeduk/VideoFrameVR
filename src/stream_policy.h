// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "decodes.h"
#include "stream_provider.h"

// Borrows only the current detail reply, for one worker call.
struct StreamPlan {
  enum class Route { Original, CopyVideo, Encode };
  Route route = Route::Original;
  std::vector<StreamQuality> qualities;
  const MovieTvTrack *video = nullptr, *audio = nullptr, *subtitle = nullptr;
  int kbps = 0;  // total, zero for uncapped
  int lines = 0;  // maximum height, zero for no preset height limit
  bool convertAudio = false;
};

// The provider supplies this file's eligible presets, including a saved
// ceiling above the source if it is still supported on this server.
MovieTvResult<StreamPlan> planStream(const MovieTvVersion& version, const MovieTvPart& part,
                                    const StreamRequest& request, const Decodes& decodes,
                                    int connectionKbps, const StreamPresets& presets);

// Can the selected file play here without any help from the server?
// Used both for a title's Download offer and for the worker's fresh check.
MovieTvResult<StreamPlan> planDownload(const MovieTvVersion& version, const Decodes& decodes,
                                      const MovieTvAbilities& abilities);

bool canPlayVideo(const DecodeLimits& limits, const MovieTvTrack& video, int width, int height);
