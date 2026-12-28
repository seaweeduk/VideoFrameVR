// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <memory>
#include <string_view>

typedef struct _cairo_surface cairo_surface_t;

// A whole PNG file as cairo draws it. Null if it isn't one, is damaged or is
// larger than this; its size is checked before any memory is taken for it.
std::shared_ptr<cairo_surface_t> readPng(std::string_view png, unsigned mostWidth, unsigned mostHeight);
