// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// One watch of one version. Only the preview worker calls read(), with
// the index in version->parts and a time within that original file.
struct MovieTvPreview {
  struct Image {
    std::vector<uint32_t> pixels;  // opaque, top row first, as in decodeJpeg
    int width = 0, height = 0;
    int64_t beginMs = 0, endMs = 0;  // [begin, end), one ms if the interval is unknown
  };
  // An empty optional means this part has no usable images for this watch.
  using Result = MovieTvResult<std::optional<Image>>;
  std::shared_ptr<const MovieTvVersion> version;
  std::function<Result(size_t part, int64_t localMs, MovieTvBrowse::Cancel)> read;
};
