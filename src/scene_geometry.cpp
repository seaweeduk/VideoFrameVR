// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "scene_geometry.h"

#include "direct_video.h"
#include "frame_scene.h"
#include "key_mask.h"
#include "picture_glow.h"
#include "texture.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>

void stereoRect(StereoLayout stereo, int eye, float* rect) {
  rect[0] = rect[1] = 1.0f;
  rect[2] = rect[3] = 0.0f;
  if (stereo == StereoLayout::SideBySide) {
    rect[0] = 0.5f;
    rect[2] = 0.5f * eye;
  } else if (stereo == StereoLayout::TopBottom) {
    rect[1] = 0.5f;
    rect[3] = 0.5f * eye;
  }
}

int surroundProjection(const VideoFormat& format, float eyeAspect, float& fisheyeFov) {
  fisheyeFov = fisheyeDegrees(format.projection) * kPi / 180.0f;
  if (fisheyeFov > 0) return 2;
  switch (format.projection) {
    case Projection::Equirect360: return 1;
    // A cubemap is wider than tall; a tall eye picture holds it turned.
    case Projection::EquiAngularCubemap: return eyeAspect < 1.0f ? 4 : 3;
    default: return 0;
  }
}

EyeData eyeData(const EyeMatrices& eye, const VkRect2D& area, int index) {
  EyeData e{};
  e.orientation[0] = eye.orientation.x;
  e.orientation[1] = eye.orientation.y;
  e.orientation[2] = eye.orientation.z;
  e.orientation[3] = eye.orientation.w;
  e.position[0] = eye.position.x;
  e.position[1] = eye.position.y;
  e.position[2] = eye.position.z;
  e.position[3] = static_cast<float>(index);
  e.tangents[0] = eye.tanLeft;
  e.tangents[1] = eye.tanRight;
  e.tangents[2] = eye.tanDown;
  e.tangents[3] = eye.tanUp;
  e.area[0] = static_cast<float>(area.offset.x);
  e.area[1] = static_cast<float>(area.offset.y);
  e.area[2] = static_cast<float>(area.extent.width);
  e.area[3] = static_cast<float>(area.extent.height);
  e.stereo[0] = e.stereo[1] = 1.0f;
  return e;
}

void toPicture(const VideoDraw& v, float (*columns)[4]) {
  const Mat4 r = v.screen.rotation();
  for (int c = 0; c < 3; ++c)
    for (int k = 0; k < 3; ++k) columns[c][k] = r.m[k * 4 + c];
}

bool correctEye(const VideoDraw& v, int index, EyeData& eye) {
  if (index >= 2 || !v.correction.eyes[index].on) return false;
  const EyeCorrection& correct = v.correction.eyes[index];
  eye.viewer[0] = correct.viewer.x;
  eye.viewer[1] = correct.viewer.y;
  eye.viewer[2] = correct.viewer.z;
  eye.viewer[3] = correct.distance;
  eye.camera[0] = correct.camera.x;
  eye.camera[1] = correct.camera.y;
  eye.camera[2] = correct.camera.z;
  return true;
}

ScreenPush screenPush(const VideoDraw& v, ClearMode clear, float sharpen, uint32_t flags,
                      const DirectFrame* yuv) {
  const ScreenSurface surface = shownSurface(v.screen, v.shown);
  ScreenPush p{};
  const Mat4& pose = surface.pose();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.pose[r][c] = pose.m[c * 4 + r];
  p.size[0] = surface.width();
  p.size[1] = surface.height();
  p.size[2] = surface.distance();
  p.size[3] = surface.radius();
  for (int c = 0; c < 3; ++c) {
    p.color[c] = v.balance[c];
    p.adjust[c] = v.adjust[c];
  }
  p.color[3] = clear == ClearMode::Transparent ? v.opacity / 100.0f : 1.0f;
  p.adjust[3] = sharpen;
  // Draw-ahead can change the crop after the scene was built.
  if (!v.photo && v.shown.hiddenY == 0) p.mode[0] = v.letterboxRow;
  p.mode[1] = flags;
  p.mode[2] = static_cast<uint32_t>(antiShimmerTaps(v.antiShimmer));
  p.mode[3] = PictureGlow::kRoomSize;
  if (yuv)
    for (int i = 0; i < 4; ++i) {
      p.yuv[i] = yuv->color().range[i];
      p.yuvMatrix[i] = yuv->color().matrix[i];
    }
  return p;
}

SurroundPush surroundPush(EyeData& eye, int index, const VideoDraw& v, ClearMode clear,
                          float sharpen, uint32_t flags, const DirectFrame* yuv) {
  SurroundPush p{};
  // Turned with the screen (head translation only through the correction's
  // motion emulation, stereo_correction.h): local space into the picture's
  // axes, the transpose of its rotation.
  toPicture(v, p.toPicture);
  for (int c = 0; c < 3; ++c) p.toPicture[c][3] = v.balance[c];
  float fisheyeFov = 0.0f;
  const int projection =
      surroundProjection(v.format, v.frameAspect * eye.stereo[0] / eye.stereo[1], fisheyeFov);
  p.params[0] = fisheyeFov;
  p.params[1] = v.screen.zoom;
  for (int c = 0; c < 3; ++c) p.adjust[c] = v.adjust[c];
  p.adjust[3] = sharpen;
  if (clear == ClearMode::KeyGreen) flags |= kKeyGreen;
  if (clear == ClearMode::Transparent) flags |= kAlphaOut;
  if (clear != ClearMode::Dark) {
    // The packed mask is centred on each eye's part at 40% of its size.
    if (v.seeThrough.packedAlpha) flags |= kPackedAlpha;
    else if (v.seeThrough.greenKey > 0) flags |= kChromaKey;
    else if (v.seeThrough.colourKey) flags |= kColourKey;
    p.alpha[0] = 0.4f * eye.stereo[0];
    p.alpha[1] = 0.4f * eye.stereo[1];
    // The green screen settings (0..100) as the shader's thresholds.
    p.chroma[0] = v.seeThrough.greenKey;
    p.chroma[1] = 0.005f + 0.045f * v.key.softness / 100.0f;
    p.chroma[2] = v.key.spill / 50.0f;
    p.chroma[3] = 6.0f * v.key.shrink / 100.0f;
    if (flags & kColourKey) {
      // A flat background: its colour in alpha.x (keyColour() in
      // video.glsl), its cut, and the part of its mask's image the frame's
      // mask fills (drawKeyMask()).
      p.chroma[0] = v.seeThrough.keyCut;
      p.chroma[1] = v.seeThrough.keySoft;
      KeyMask::scale(v.texture->width, v.texture->height, &p.chroma[2]);
      p.alpha[0] = v.seeThrough.packedKeyColour();
    }
  }
  if (correctEye(v, index, eye)) flags |= kCorrect;
  p.mode[0] = static_cast<uint32_t>(projection);
  p.mode[1] = flags;
  p.mode[2] = static_cast<uint32_t>(antiShimmerTaps(v.antiShimmer));
  p.mode[3] = clear == ClearMode::Transparent ? static_cast<uint32_t>(v.opacity) : 100;
  // A mask or key reads the frame as it came (SeeThrough::readsFrame); the
  // picture settings are applied to what is shown (a general pipeline, as
  // they aren't neutral then), a video's as mpv does (its Kr, Kb).
  const bool readsFrame = clear != ClearMode::Dark && v.seeThrough.readsFrame();
  if (yuv) {
    const YuvColor& c = yuv->color();
    for (int i = 0; i < 4; ++i) p.yuv[i] = readsFrame ? c.neutralRange[i] : c.range[i];
    p.params[2] = c.matrix[0];
    p.params[3] = c.matrix[1];
    p.alpha[2] = c.matrix[2];
    p.alpha[3] = c.matrix[3];
  } else if (readsFrame) {
    p.params[2] = kImageKr;
    p.params[3] = kImageKb;
  }
  return p;
}

VkRect2D insideScreen(const VideoDraw& v, const EyeMatrices& eye, const VkRect2D& area) {
  constexpr int kMostColumns = 65;
  constexpr float kMargin = 8.0f;
  struct Point {
    float x, y;
  };
  struct Box {
    float left, top, right, bottom;
  };
  const ScreenSurface surface = shownSurface(v.screen, v.shown);
  const float x0 = static_cast<float>(area.offset.x), y0 = static_cast<float>(area.offset.y);
  const float x1 = x0 + area.extent.width, y1 = y0 + area.extent.height;
  bool seen = true;
  auto project = [&](float x, float y) {
    const Vec3 p = transformPoint(eye.view, surface.point(x, y));
    const float depth = -p.z;
    // Well inside the eyes' clip planes, 0.05 and 100 m.
    if (!(depth > 0.1f && depth < 90.0f)) seen = false;
    return Point{x0 + (p.x / depth - eye.tanLeft) / (eye.tanRight - eye.tanLeft) * (x1 - x0),
                 y0 + (eye.tanUp - p.y / depth) / (eye.tanUp - eye.tanDown) * (y1 - y0)};
  };
  // Along the bottom, then back along the top, and the first point again.
  const int columns = surface.radius() > 0.0f ? kMostColumns : 2, count = 2 * columns;
  Point outline[2 * kMostColumns + 1];
  for (int i = 0; i < columns; ++i) {
    const float x = (-0.5f + static_cast<float>(i) / (columns - 1)) * surface.width();
    outline[i] = project(x, -0.5f * surface.height());
    outline[count - 1 - i] = project(x, 0.5f * surface.height());
  }
  outline[count] = outline[0];
  const Point centre = project(0.0f, 0.0f);
  if (!seen) return {};
  auto turn = [](Point a, Point b, Point c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
  };
  // All its triangles the same way round, so the outline winds around a
  // point only where the screen covers it.
  int forward = 0, backward = 0;
  for (int i = 0; i + 1 < columns; ++i) {
    const Point b0 = outline[i], b1 = outline[i + 1];
    const Point t0 = outline[count - 1 - i], t1 = outline[count - 2 - i];
    for (const float t : {turn(b0, t0, b1), turn(t0, t1, b1)}) {
      forward += t > 0.0f;
      backward += t < 0.0f;
    }
  }
  if (forward && backward) return {};
  // A curve's outline, cheaper to search: every 4th column, and how far the
  // others stray from it, which the margin grows by.
  const int step = columns > 2 ? 4 : 1;
  Point ring[2 * kMostColumns + 1];
  int corners = 0, last = 0;
  float stray = 0.0f;
  for (int i = 0; i <= count; ++i) {
    const int column = i < columns ? i : count - 1 - i;
    if (i < count && column % step != 0) continue;
    if (i > 0) {
      const Point a = outline[last], b = outline[i];
      const float length = std::hypot(b.x - a.x, b.y - a.y);
      for (int j = last + 1; j < i && length > 0.0f; ++j)
        stray = std::max(stray, std::abs(turn(a, b, outline[j])) / length);
    }
    ring[corners++] = outline[i];
    last = i;
  }
  const float margin = kMargin + stray;
  // Whether a box, cut to the area and grown by the margin, is all screen:
  // no edge of the outline reaches into it, and the outline winds around it.
  auto covered = [&](const Box& box) {
    const float left = std::max(box.left, x0) - margin, top = std::max(box.top, y0) - margin;
    const float right = std::min(box.right, x1) + margin;
    const float bottom = std::min(box.bottom, y1) + margin;
    if (right - left <= 2 * margin || bottom - top <= 2 * margin) return false;
    const Point mid{0.5f * (left + right), 0.5f * (top + bottom)};
    int winding = 0;
    for (int i = 0; i + 1 < corners; ++i) {
      const Point a = ring[i], b = ring[i + 1];
      const float dx = b.x - a.x, dy = b.y - a.y;
      // It reaches in where their bounds meet and the box's corners are not
      // all on one side of its line.
      if (std::max(a.x, b.x) >= left && std::min(a.x, b.x) <= right &&
          std::max(a.y, b.y) >= top && std::min(a.y, b.y) <= bottom) {
        const float side[4] = {turn(a, b, {left, top}), turn(a, b, {right, top}),
                               turn(a, b, {left, bottom}), turn(a, b, {right, bottom})};
        if (!std::all_of(side, side + 4, [](float t) { return t > 0.0f; }) &&
            !std::all_of(side, side + 4, [](float t) { return t < 0.0f; }))
          return false;
      }
      if ((a.y <= mid.y) != (b.y <= mid.y) && a.x + (mid.y - a.y) * dx / dy > mid.x)
        winding += dy > 0.0f ? 1 : -1;
    }
    return winding != 0;
  };
  // From the middle toward the outline's bounds, halving: the same share
  // every way, then wider, then taller.
  float left = centre.x, top = centre.y, right = centre.x, bottom = centre.y;
  for (int i = 0; i < count; ++i) {
    const Point p = outline[i];
    left = std::min(left, p.x);
    top = std::min(top, p.y);
    right = std::max(right, p.x);
    bottom = std::max(bottom, p.y);
  }
  auto box = [&](float sx, float sy) {
    return Box{centre.x - sx * (centre.x - left), centre.y - sy * (centre.y - top),
               centre.x + sx * (right - centre.x), centre.y + sy * (bottom - centre.y)};
  };
  auto largest = [](auto fitsAt, float low) {  // fitsAt(low) holds
    if (fitsAt(1.0f)) return 1.0f;
    float high = 1.0f;
    for (int k = 0; k < 10; ++k) {
      const float mid = 0.5f * (low + high);
      (fitsAt(mid) ? low : high) = mid;
    }
    return low;
  };
  const float s = largest([&](float t) { return covered(box(t, t)); }, 0.0f);
  if (s <= 0.0f) return {};
  const float sx = largest([&](float t) { return covered(box(t, s)); }, s);
  const float sy = largest([&](float t) { return covered(box(sx, t)); }, s);
  const Box b = box(sx, sy);
  const int32_t l = static_cast<int32_t>(std::ceil(std::max(b.left, x0)));
  const int32_t t = static_cast<int32_t>(std::ceil(std::max(b.top, y0)));
  const int32_t r = static_cast<int32_t>(std::floor(std::min(b.right, x1)));
  const int32_t d = static_cast<int32_t>(std::floor(std::min(b.bottom, y1)));
  // Under a 64th of the area is not worth three more draws.
  if (r <= l || d <= t ||
      64ll * (r - l) * (d - t) < static_cast<int64_t>(area.extent.width) * area.extent.height)
    return {};
  return {{l, t}, {static_cast<uint32_t>(r - l), static_cast<uint32_t>(d - t)}};
}
