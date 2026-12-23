// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "open_request.h"

#include <string>
#include <string_view>
#include <variant>
#include <vector>

// DeoVR's single-video JSON (a scene's details, as DeoVR fetches them from
// a scene list's `video_url`), with VideoFrameVR's own additions under the
// `videoframevr` key: what to open, or why it can't be. Nothing in it knows
// where the JSON came from.
namespace deovr {

// Its sender's word for why it can't be played (`videoframevr.error`), a
// sentence for the user from it, and the video's title if it gave one.
// Empty for a reply that isn't a video's details at all ("failed", and no
// sentence: the app says its own).
struct Unplayable {
  std::string reason;
  std::string message;
  std::string title;
};

// What the details open. `codecs`: what this device plays (DeoVR's
// encoding names; HEVC as "hevc"): keep the first playable encoding at
// each size. An address as `path` wins. The key, if
// the details give one, is `keyIssuer`'s. Only http(s) addresses open.
// Ignore SponsorBlock data unless requested for this open.
std::variant<OpenRequest, Unplayable> readDetails(std::string_view json, const std::string& keyIssuer,
                                                  const std::vector<std::string>& codecs, bool sponsorBlock = false);

}  // namespace deovr
