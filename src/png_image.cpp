// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "png_image.h"

#include <cairo.h>
#include <glib.h>

#include <cstdint>
#include <cstring>

std::shared_ptr<cairo_surface_t> readPng(std::string_view png, unsigned mostWidth, unsigned mostHeight) {
  if (png.size() < 33 || std::memcmp(png.data(), "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)) return {};
  // IHDR's dimensions are big endian.
  auto dimension = [&](size_t offset) {
    uint32_t value;
    std::memcpy(&value, png.data() + offset, sizeof(value));
    return GUINT32_FROM_BE(value);
  };
  const auto width = dimension(16), height = dimension(20);
  if (!width || width > mostWidth || !height || height > mostHeight) return {};
  auto read = [](void* data, unsigned char* out, unsigned int count) {
    auto& input = *static_cast<std::string_view*>(data);
    if (count > input.size()) return CAIRO_STATUS_READ_ERROR;
    std::memcpy(out, input.data(), count);
    input.remove_prefix(count);
    return CAIRO_STATUS_SUCCESS;
  };
  std::shared_ptr<cairo_surface_t> image(cairo_image_surface_create_from_png_stream(read, &png),
                                         cairo_surface_destroy);
  if (cairo_surface_status(image.get()) != CAIRO_STATUS_SUCCESS || !png.empty()) return {};
  return image;
}
