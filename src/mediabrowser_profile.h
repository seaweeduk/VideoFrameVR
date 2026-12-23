// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_hls.h"
#include "server_json.h"

namespace mediabrowser {

// One destination file. PlaybackInfo supplies the remaining HLS fields
// (the play session and master URL) only after permission is checked.
struct PlaybackProfile {
  server_json::json body;
  std::vector<StreamQuality> qualities;
  std::optional<HlsRequest> hls;
  bool convertAudio = false;
};

MovieTvResult<PlaybackProfile> playbackProfile(const MovieTvPart& part, bool mvc, const StreamRequest& request,
                                              const Decodes& decodes, double local, StreamPresets presets,
                                              PlaybackProtocol protocol, int connectionKbps);

}  // namespace mediabrowser
