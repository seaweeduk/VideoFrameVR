// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "value_ranges.h"
#include "xmath.h"

#include <algorithm>
#include <cstdint>

// Where the eyes are in a 180°/360° video, off the middle of the sphere it
// is drawn on: in the sphere's radii, along the picture's own axes, so that
// it goes with the picture when that is turned. Kept per video
// (VideoSettings::viewpoint). The head's emulated motion is added to it, and
// stereo_correction.h limits the two together.
enum class ViewAxis : uint8_t {
  Forward,  // toward the picture
  Up,
  Right,
  Count
};
constexpr int kViewAxes = static_cast<int>(ViewAxis::Count);

// The units of its ranges, commands and texts in a radius: a tenth of a
// percent each.
constexpr float kViewpointUnits = 1000;

// How far the viewpoint goes along an axis each way, in kViewpointUnits, as
// the menu's sliders set it.
constexpr ValueRange viewpointRange(ViewAxis axis) {
  return axis == ViewAxis::Forward ? value_range::kViewpoint : value_range::kViewpointAcross;
}

struct Viewpoint {
  float along[kViewAxes] = {};  // radii, by ViewAxis

  float operator[](ViewAxis axis) const { return along[static_cast<int>(axis)]; }
  // Moved to `radii` along `axis`, within its range.
  void set(ViewAxis axis, float radii) {
    const float most = viewpointRange(axis).most / kViewpointUnits;
    along[static_cast<int>(axis)] = std::clamp(radii, -most, most);
  }
  bool centered() const {
    return std::all_of(std::begin(along), std::end(along), [](float a) { return a == 0; });
  }
  // As a point in the picture's axes (x right, y up, -z toward the picture).
  Vec3 offset() const {
    return {(*this)[ViewAxis::Right], (*this)[ViewAxis::Up], -(*this)[ViewAxis::Forward]};
  }

  bool operator==(const Viewpoint& o) const {
    return std::equal(std::begin(along), std::end(along), std::begin(o.along));
  }
  bool operator!=(const Viewpoint& o) const { return !(*this == o); }
};
