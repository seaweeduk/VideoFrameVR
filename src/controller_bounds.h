// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

struct EyeMatrices;

// What an eye sees of something: the tangents it lies between, and how far
// ahead of the eye it begins and ends (meters along the eye's forward axis).
struct SeenBox {
  float left = 0, right = 0, down = 0, up = 0;
  float nearest = 0, farthest = 0;
};

// The part of a controller's bounds inside an eye's view and at least
// `nearest` ahead of it. The bounds are a box, low..high, and a sphere, both
// in a space that `toLocal` places in local space without scaling it; the
// controller is inside both. False if the eye sees none of the box. Bounds
// that are partly out of view, beside the eye or behind it give what remains
// of them; they are not left out.
struct ControllerBounds {
  Vec3 low, high;
  Vec3 centre;
  float radius = 0;
};
bool seenBounds(const Mat4& toLocal, const ControllerBounds& bounds, const EyeMatrices& eye,
                float nearest, SeenBox& out);
