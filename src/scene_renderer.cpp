#include "scene_renderer.h"

#include "eye_targets.h"
#include "direct_video.h"
#include "gl_interop.h"
#include "mirror_window.h"
#include "uploader.h"
#include "visible_part.h"
#include "vr_space.h"
#include "xr_context.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/fullscreen.vert.h"
#include "shaders/sky.frag.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// The sky: a cubemap made once at startup. 1280 texels a face: 11 a degree
// at a face's centre (as the 4096-wide equirect it replaced had at the
// horizon), more towards its edges.
constexpr uint32_t kSkySize = 1280;
constexpr uint32_t kCubeFaces = 6;

VkClearColorValue clearColor(ClearMode mode) {
  switch (mode) {
    case ClearMode::KeyGreen: return {{0.0f, 1.0f, 0.0f, 1.0f}};
    case ClearMode::Transparent: return {{0.0f, 0.0f, 0.0f, 0.0f}};
    case ClearMode::Dark: break;
  }
  return {{0.004f, 0.004f, 0.006f, 1.0f}};
}

}  // namespace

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

namespace {

// Backgrounds see the eye in the floor's coordinates: -Z is forward for all of them.
EyeData roomEye(EyeData eye, const EyeMatrices& pose, const FloorPose& floor) {
  const Quat turn = floor.localToRoom * pose.orientation;
  const Vec3 position = floor.pointInRoom(pose.position);
  eye.orientation[0] = turn.x;
  eye.orientation[1] = turn.y;
  eye.orientation[2] = turn.z;
  eye.orientation[3] = turn.w;
  eye.position[0] = position.x;
  eye.position[1] = position.y;
  eye.position[2] = position.z;
  return eye;
}

// Video v's turn as the surround shader takes it: local space into the
// picture's axes, the transpose of its rotation (columns).
void toPicture(const VideoDraw& v, float (*columns)[4]) {
  const Mat4 r = v.screen.rotation();
  for (int c = 0; c < 3; ++c)
    for (int k = 0; k < 3; ++k) columns[c][k] = r.m[k * 4 + c];
}

// The stereo correction for eye `index` into eye, if on.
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

// mpv's image: BT.709's Kr and Kb.
constexpr float kImageKr = 0.2126f, kImageKb = 0.0722f;

// A video's picture as the pipelines read it.
struct VideoSource {
  const DirectFrame* yuv = nullptr;  // a decoded frame, else none
  // A Q10C frame: its TP10 descriptors, for the pipelines for them; a Q08C
  // one: its image, for those of its chroma siting (no sharpening: with it
  // on, VideoPlayer::setSharpened has mpv convert frames).
  bool tp10 = false;
  int q08c = -1;  // its chroma siting; -1 for other frames
  Pipelines::SurroundSource surround = Pipelines::kImage;
};

// direct: decoded frames are drawn as they came (DirectVideo).
VideoSource videoSource(const Texture* texture, bool direct) {
  VideoSource s;
  s.yuv = texture ? texture->yuv : nullptr;
  s.tp10 = s.yuv && s.yuv->tp10() && direct;
  s.q08c = s.yuv && direct ? s.yuv->q08c() : -1;
  s.surround = s.tp10        ? Pipelines::kTp10
               : s.q08c >= 0 ? static_cast<Pipelines::SurroundSource>(Pipelines::kYcbcr + s.q08c)
               : s.yuv       ? Pipelines::kPlanes
                             : Pipelines::kImage;
  return s;
}

// What the eyes can read of a frame that changes the colour key's mask
// (none: the whole part): a rectangle per eye's part, one for both of a
// mono video. Returns how many.
int keyMaskNeeds(const VideoDraw& v, const EyeFrame& eyes, const EyeMatrices* matrices, bool mono,
                 KeyMask::Rect (&needs)[2]) {
  int count = 0;
  for (int i = 0; i < eyes.count && i < 2; ++i) {
    // As drawVideo() draws this eye.
    EyeData eye = eyeData(matrices[i], eyes.eyes[i].area, i);
    stereoRect(v.format.stereo, i, eye.stereo);
    VisibleView view;
    for (int k = 0; k < 4; ++k) {
      view.tangents[k] = eye.tangents[k];
      view.orientation[k] = eye.orientation[k];
    }
    float columns[3][4];
    toPicture(v, columns);
    for (int c = 0; c < 3; ++c)
      for (int k = 0; k < 3; ++k) view.toPicture[c][k] = columns[c][k];
    view.zoom = v.screen.zoom;
    view.correct = correctEye(v, i, eye) && eye.viewer[3] > 0.0f;
    for (int k = 0; k < 3; ++k) {
      view.viewer[k] = eye.viewer[k];
      view.camera[k] = eye.camera[k];
    }
    view.distance = eye.viewer[3];
    view.projection = surroundProjection(
        v.format, v.frameAspect * eye.stereo[0] / eye.stereo[1], view.fisheyeFov);
    view.flip = v.flip;
    UvBounds bounds;
    if (!visiblePart(view, bounds)) return 0;
    const KeyMask::Rect r =
        KeyMask::needed(eye.stereo, bounds, v.texture->width, v.texture->height);
    if (count == 1 && mono)
      needs[0] = {std::min(needs[0].x0, r.x0), std::min(needs[0].y0, r.y0),
                  std::max(needs[0].x1, r.x1), std::max(needs[0].y1, r.y1)};
    else
      needs[count++] = r;
  }
  return count;
}

// The flat screen's push constants. flags: drawVideo()'s.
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
  p.mode[1] = flags;
  p.mode[2] = static_cast<uint32_t>(antiShimmerTaps(v.antiShimmer));
  if (yuv)
    for (int i = 0; i < 4; ++i) {
      p.yuv[i] = yuv->color().range[i];
      p.yuvMatrix[i] = yuv->color().matrix[i];
    }
  return p;
}

// A surround draw's push constants for eye `index`, its correction (if on)
// into eye. flags: drawVideo()'s; with this draw's added, in mode.y.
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

// A rectangle of the eye's pixels (in `area`) that the opaque flat screen
// covers wholly, as screen.vert draws it: its 65 columns projected (a flat
// one's two outer ones, the rest in line with them), kept kMargin pixels
// inside them (rounding, and a density map's coarse
// fragments, whose one sample decides all their pixels), rounded inward.
// Empty where that can't be shown: the screen near or behind the eye, folded
// over itself, or too little of it in view to be worth more draws.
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

// The picture as the flat screen shows it, for a capture filling the view:
// the screen at the anchor, unturned and unbent, seen from there.
struct FlatPicture {
  VideoDraw draw;
  EyeMatrices eye;
  // What makes what it shows: its picture and how it is drawn.
  struct Look {
    const void* image;
    uint64_t generation;
    float size[3], adjust[3], balance[3];
    float range[4];  // a held decoded frame's, which the picture's adjustments change in place
    uint32_t bits;
  } look;
};

// One tap per pixel (Off): captures are blurred far more right after, and
// on the Steam Frame the four of On made the capture cost twice as much.
FlatPicture flatPicture(const VideoDraw& video) {
  FlatPicture f;
  f.draw = video;
  f.draw.screen = ScreenPlacement{};
  f.draw.screen.size = video.screen.size;
  f.draw.screen.size.curve = 0.0f;
  f.draw.screen.size.elevation = 0.0f;  // straight ahead of captureEye
  f.draw.antiShimmer = AntiShimmer::Off;
  f.draw.correction = StereoCorrection{};
  const ScreenSurface plane = shownSurface(f.draw.screen, video.shown);
  f.eye = ScreenLight::captureEye(plane.width(), plane.height(), plane.distance());
  FlatPicture::Look& look = f.look;
  std::memset(&look, 0, sizeof look);
  const Texture& t = *video.texture;
  look.image = t.yuv ? static_cast<const void*>(t.yuv) : t.shared ? static_cast<const void*>(t.shared)
                                                                  : static_cast<const void*>(t.image);
  look.generation = t.yuv ? t.yuv->serial() : t.shared ? t.shared->content() : 0;
  if (t.yuv) std::copy(t.yuv->color().range, t.yuv->color().range + 4, look.range);
  look.size[0] = plane.width();
  look.size[1] = plane.height();
  look.size[2] = plane.distance();
  for (int i = 0; i < 3; ++i) {
    look.adjust[i] = video.adjust[i];
    look.balance[i] = video.balance[i];
  }
  look.bits = uint32_t(video.flip) | uint32_t(video.tvGamma) << 1 | uint32_t(video.photo) << 2 |
              uint32_t(video.mipmaps) << 3 | uint32_t(video.look) << 4 |
              uint32_t(video.format.stereo) << 8;
  return f;
}

// The part of `a` inside `b`: no width if none.
VkRect2D intersection(const VkRect2D& a, const VkRect2D& b) {
  const int32_t left = std::max(a.offset.x, b.offset.x), top = std::max(a.offset.y, b.offset.y);
  const int32_t right = std::min(a.offset.x + static_cast<int32_t>(a.extent.width),
                                 b.offset.x + static_cast<int32_t>(b.extent.width));
  const int32_t bottom = std::min(a.offset.y + static_cast<int32_t>(a.extent.height),
                                  b.offset.y + static_cast<int32_t>(b.extent.height));
  if (right <= left || bottom <= top) return {};
  return {{left, top}, {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}};
}

// A full-view triangle drawn in
// `area` except `hole`: in up to four bands around it, each with its own
// scissor, which is then the area's again.
void drawAround(VkCommandBuffer cmd, const VkRect2D& area, const VkRect2D& hole) {
  if (hole.extent.width == 0) {
    vkCmdDraw(cmd, 3, 1, 0, 0);
    return;
  }
  const int32_t left = area.offset.x, top = area.offset.y;
  const int32_t right = left + static_cast<int32_t>(area.extent.width);
  const int32_t bottom = top + static_cast<int32_t>(area.extent.height);
  const int32_t holeRight = hole.offset.x + static_cast<int32_t>(hole.extent.width);
  const int32_t holeBottom = hole.offset.y + static_cast<int32_t>(hole.extent.height);
  const VkRect2D bands[4] = {
      {{left, top}, {area.extent.width, static_cast<uint32_t>(hole.offset.y - top)}},
      {{left, holeBottom}, {area.extent.width, static_cast<uint32_t>(bottom - holeBottom)}},
      {{left, hole.offset.y}, {static_cast<uint32_t>(hole.offset.x - left), hole.extent.height}},
      {{holeRight, hole.offset.y}, {static_cast<uint32_t>(right - holeRight), hole.extent.height}}};
  for (const VkRect2D& band : bands) {
    if (band.extent.width == 0 || band.extent.height == 0) continue;
    vkCmdSetScissor(cmd, 0, 1, &band);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdSetScissor(cmd, 0, 1, &area);
}

}  // namespace

SceneRenderer::~SceneRenderer() {
  if (!gpu_) return;
  gpu_->retire(skyImage_);
  gpu_->retire(auroraNoiseImage_);
}

bool SceneRenderer::init(GpuContext& gpu, GlInterop& interop, Uploader& uploader,
                         EyeTargets& targets) {
  gpu_ = &gpu;
  interop_ = &interop;
  participants_[0] = &interop;
  uploader_ = &uploader;
  targets_ = &targets;
  viewLight_.init(gpu, targets.plainRenderPass(), targets.format());
  screenLight_.init(gpu, pipelines_, targets.plainRenderPass(), targets.format());
  glow_.init(gpu, pipelines_, targets.plainRenderPass(), targets.format());
  return keyMask_.initPasses(gpu) &&
         pipelines_.init(gpu, targets.renderPass(), targets.plainRenderPass(),
                         keyMask_.distancePass(), keyMask_.reachPass()) &&
         keyMask_.init(pipelines_) && controllers_.init(gpu, pipelines_) && createSky() &&
         createAuroraNoise();
}

// Renders the night sky once into a mipmapped cubemap, a face per pass, on
// the GPU at startup.
bool SceneRenderer::createSky() {
  GpuContext& gpu = *gpu_;
  VkDevice d = gpu.device();
  const uint32_t levels = 1 + static_cast<uint32_t>(std::floor(std::log2(kSkySize)));
  if (!gpu.createImage(kSkySize, kSkySize, levels, VK_FORMAT_R8G8B8A8_SRGB,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       skyImage_, "sky", VK_SAMPLE_COUNT_1_BIT, true))
    return false;

  VkAttachmentDescription2 color{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
  color.format = VK_FORMAT_R8G8B8A8_SRGB;
  color.samples = VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // every pixel is drawn
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  color.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkAttachmentReference2 ref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  ref.attachment = 0;
  ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  ref.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  VkSubpassDependency2 dep{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2};
  dep.srcSubpass = 0;
  dep.dstSubpass = VK_SUBPASS_EXTERNAL;
  dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dep.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
  dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  dep.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  VkRenderPassCreateInfo2 passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
  passInfo.attachmentCount = 1;
  passInfo.pAttachments = &color;
  passInfo.subpassCount = 1;
  passInfo.pSubpasses = &subpass;
  passInfo.dependencyCount = 1;
  passInfo.pDependencies = &dep;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkImageView faces[kCubeFaces] = {};  // each face's full-size level
  VkFramebuffer framebuffers[kCubeFaces] = {};
  VkPipeline pipeline = VK_NULL_HANDLE;
  // A failed create leaves its output undefined: such a handle is reset, so
  // the cleanup below only destroys what exists.
  bool ok = gpu.check(vkCreateRenderPass2(d, &passInfo, nullptr, &pass), "sky render pass");
  if (!ok) pass = VK_NULL_HANDLE;
  for (uint32_t f = 0; ok && f < kCubeFaces; ++f) {
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = skyImage_.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_SRGB;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, f, 1};
    ok = gpu.check(vkCreateImageView(d, &view, nullptr, &faces[f]), "sky view");
    if (!ok) {
      faces[f] = VK_NULL_HANDLE;
      break;
    }
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass;
    fb.attachmentCount = 1;
    fb.pAttachments = &faces[f];
    fb.width = kSkySize;
    fb.height = kSkySize;
    fb.layers = 1;
    ok = gpu.check(vkCreateFramebuffer(d, &fb, nullptr, &framebuffers[f]), "sky framebuffer");
    if (!ok) framebuffers[f] = VK_NULL_HANDLE;
  }
  if (ok) {
    pipeline = pipelines_.create(
        {kSpirv_fullscreen_vert, kSpirv_sky_frag, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false},
        pass, "sky pipeline");
    ok = pipeline != VK_NULL_HANDLE;
  }
  VkCommandBuffer cmd = ok ? gpu.beginOneShot() : VK_NULL_HANDLE;
  if (cmd) {
    for (uint32_t f = 0; f < kCubeFaces; ++f) {
      VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      begin.renderPass = pass;
      begin.framebuffer = framebuffers[f];
      begin.renderArea = {{0, 0}, {kSkySize, kSkySize}};
      VkSubpassBeginInfo subpassBegin{VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO};
      subpassBegin.contents = VK_SUBPASS_CONTENTS_INLINE;
      vkCmdBeginRenderPass2(cmd, &begin, &subpassBegin);
      const VkViewport viewport{0, 0, static_cast<float>(kSkySize), static_cast<float>(kSkySize),
                                0, 1};
      vkCmdSetViewport(cmd, 0, 1, &viewport);
      vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      const int32_t face = static_cast<int32_t>(f);  // sky.frag's push constant
      vkCmdPushConstants(cmd, pipelines_.layout(),
                         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(face),
                         &face);
      vkCmdDraw(cmd, 3, 1, 0, 0);
      VkSubpassEndInfo end{VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
      vkCmdEndRenderPass2(cmd, &end);
    }
    recordMipmaps(cmd, skyImage_.image, kSkySize, kSkySize, levels, 0, kCubeFaces);
    ok = gpu.submitOneShot(cmd) != 0;
  } else {
    ok = false;
  }
  gpu.retire([d, pass, faces, framebuffers, pipeline] {
    if (pipeline) vkDestroyPipeline(d, pipeline, nullptr);
    for (VkFramebuffer fb : framebuffers)
      if (fb) vkDestroyFramebuffer(d, fb, nullptr);
    for (VkImageView v : faces)
      if (v) vkDestroyImageView(d, v, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
  if (!ok) return false;
  sky_.image = skyImage_.image;
  sky_.view = skyImage_.view;
  sky_.width = kSkySize;
  sky_.height = kSkySize;
  sky_.levels = levels;
  return true;
}

// The shafts' noise strip and its mip levels, uploaded once.
bool SceneRenderer::createAuroraNoise() {
  GpuContext& gpu = *gpu_;
  const std::vector<uint8_t> bytes = auroraNoiseLevels();
  GpuBuffer staging;
  if (!gpu.createImage(kAuroraNoiseWidth, 1, kAuroraNoiseLevels, VK_FORMAT_R8_UNORM,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       auroraNoiseImage_, "aurora noise") ||
      !gpu.createBuffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging,
                        "aurora noise upload"))
    return false;
  std::memcpy(staging.mapped, bytes.data(), bytes.size());
  gpu.flush(staging, 0, VK_WHOLE_SIZE);
  VkCommandBuffer cmd = gpu.beginOneShot();
  bool ok = cmd != VK_NULL_HANDLE;
  if (ok) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = auroraNoiseImage_.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kAuroraNoiseLevels, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copies[kAuroraNoiseLevels] = {};
    for (uint32_t l = 0; l < kAuroraNoiseLevels; ++l) {
      copies[l].bufferOffset = l * kAuroraNoiseWidth;
      copies[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
      copies[l].imageExtent = {std::max(1u, kAuroraNoiseWidth >> l), 1, 1};
    }
    vkCmdCopyBufferToImage(cmd, staging.buffer, auroraNoiseImage_.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAuroraNoiseLevels, copies);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &b);
    ok = gpu.submitOneShot(cmd) != 0;
  }
  gpu.retire(staging);
  if (!ok) return false;
  auroraNoise_.image = auroraNoiseImage_.image;
  auroraNoise_.view = auroraNoiseImage_.view;
  auroraNoise_.width = kAuroraNoiseWidth;
  auroraNoise_.height = 1;
  auroraNoise_.levels = kAuroraNoiseLevels;
  return true;
}

void SceneRenderer::setDirectVideo(DirectVideo* direct) {
  direct_ = direct;
  participants_[1] = direct;
  if (direct && direct->tp10SetLayout() &&
      pipelines_.initTp10(direct->tp10SetLayout(), direct->tp10MaskSetLayout())) {
    direct->setTp10Mask(keyMask_.maskView(), pipelines_.sampler(Pipelines::kVideoBase));
    direct->enableTp10(pipelines_.sampler(Pipelines::kVideoBase));
  }
  if (direct && direct->q08cSetLayouts() && pipelines_.initQ08c(direct->q08cSetLayouts()))
    direct->enableQ08c();
  if (direct && pipelines_.initHdr()) direct->enableHdr();
}

void SceneRenderer::timestamp(GpuContext::FrameSlot& slot, Timestamp t,
                              VkPipelineStageFlagBits stage) {
  if (!slot.queries) return;
  vkCmdWriteTimestamp(slot.cmd, stage, slot.queries, t);
  slot.timestampsWritten = t + 1;
}

void SceneRenderer::pushEye(VkCommandBuffer cmd, const EyeData& eye) {
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(EyeData), &eye);
}

template <typename T>
void SceneRenderer::pushDraw(VkCommandBuffer cmd, const T& draw) {
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     kDrawPushOffset, sizeof(T), &draw);
}

bool SceneRenderer::record(GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                           const EyeMatrices* matrices, const FrameScene& scene, double time,
                           std::vector<SemaphoreWait>& waits) {
  VkCommandBuffer cmd = slot.cmd;
  screenLight_.collect();
  glow_.collect();
  slot.timestampsWritten = 0;
  if (slot.queries) vkCmdResetQueryPool(cmd, slot.queries, 0, kCount);
  timestamp(slot, kStart, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);

  // A picture GL is still drawing into is not shown.
  std::optional<VideoDraw> video = scene.video;
  if (video && video->texture && video->texture->shared &&
      !interop_->useInFrame(*video->texture->shared))
    video->texture = nullptr;
  if (video && video->texture && video->texture->yuv) {
    if (direct_) direct_->useInFrame(*video->texture->yuv);
    else video->texture = nullptr;
  }
  for (const OverlayDraw& item : scene.overlays)
    if (const PreviewItem* preview = std::get_if<PreviewItem>(&item))
      if (preview->texture && preview->texture->shared)
        interop_->useInFrame(*preview->texture->shared);
  interop_->frameWaits(waits);
  const size_t sharedWaits = waits.size();
  if (direct_ && !direct_->frameWaits(waits)) {
    waits.resize(sharedWaits);
    direct_->frameAbandoned();
    if (video && video->texture && video->texture->yuv) video->texture = nullptr;
  }
  uploader_->record(cmd, slot.index);
  for (FrameParticipant* p : participants_)
    if (p) p->recordAcquires(cmd);
  timestamp(slot, kUploaded, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  // The colour key's mask, before any pass reads it.
  if (video && !testPattern_) drawKeyMask(cmd, *video, scene.clear, eyes, matrices);
  timestamp(slot, kKeyMaskDone, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  recordScreenLight(slot, eyes, matrices, scene, video ? &*video : nullptr);
  recordPictureGlow(slot, scene, video ? &*video : nullptr);
  timestamp(slot, kLightDone, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  recordControllers(slot, eyes, matrices, scene, video ? &*video : nullptr, time);

  for (int i = 0; i < eyes.count; ++i) {
    const EyeImage& image = eyes.eyes[i];
    VkClearColorValue clear = clearColor(scene.clear);
    // With a picture open Afterglow draws only its horizon's part of the
    // view (drawAfterglow), and the rest is this clear: black, not the dark
    // grey other looks clear to, which would show beside it.
    if (scene.environment == Environment::Afterglow && scene.clear == ClearMode::Dark)
      clear = VkClearColorValue{{0.0f, 0.0f, 0.0f, 1.0f}};
    if (testPattern_) {
      const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(time * 2.0));
      clear = i == 0 ? VkClearColorValue{{0.25f + 0.5f * pulse, 0.05f, 0.05f, 1.0f}}
                     : VkClearColorValue{{0.05f, 0.05f, 0.25f + 0.5f * pulse, 1.0f}};
    }
    targets_->beginEye(cmd, i, image, clear);
    plainEye_ = !image.densityMap;
    if (!testPattern_) {
      const EyeData eye = eyeData(matrices[i], image.area, i);
      // Not drawn where the opaque screen will cover it.
      const bool opaqueScreen = video && video->texture &&
                                video->format.projection == Projection::Flat &&
                                scene.clear == ClearMode::Dark;
      const VkRect2D hole = opaqueScreen && scene.environment != Environment::None
                                ? insideScreen(*video, matrices[i], image.area)
                                : VkRect2D{};
      if (scene.environment != Environment::None) {
        const EyeData room = roomEye(eye, matrices[i], scene.floor);
        if (scene.environment == Environment::NightSky) drawSky(cmd, room, image.area, hole);
        else if (scene.environment == Environment::SteamVr)
          drawAurora(cmd, room, scene.aurora, image.area, hole);
        else if (scene.environment == Environment::Afterglow) {
          drawAfterglow(cmd, room, scene, eyes, matrices, i, image.area, hole);
          if (video) drawAfterglowLight(cmd, eye, scene, *video);
        }
      }
      if (video) drawVideo(cmd, eye, i, *video, scene.clear, video->sharpen);
      if (video && video->texture && !scene.onPicture.empty())
        drawOverlays(cmd, eye, matrices[i], scene.onPicture, scene.pointer);
      if (!scene.overlays.empty()) drawOverlays(cmd, eye, matrices[i], scene.overlays, scene.pointer);
      drawControllers(cmd, eye, i);
    }
    if (scene.showFoveation) {
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.foveation(plainEye_));
      pushDraw(cmd, scene.foveation[i]);
      vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    targets_->endEye(cmd, image);
    timestamp(slot, i == 0 ? kEye0Done : kEye1Done, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  }
  if (eyes.count < 2) timestamp(slot, kEye1Done, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  for (FrameParticipant* p : participants_)
    if (p) p->recordReleases(cmd);
  if (mirror_ && eyes.count > 0) mirror_->record(cmd, eyes.eyes[0], waits);
  timestamp(slot, kEnd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  return !scene.video || !scene.video->texture || video->texture;
}

void SceneRenderer::recordControllers(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                                      const EyeMatrices* matrices, const FrameScene& scene,
                                      const VideoDraw* video, double time) {
  const bool drawn = std::any_of(std::begin(scene.controllers), std::end(scene.controllers),
                                 [](const ControllerItem& c) { return c.opacity > 0; });
  const bool picture = drawn && eyes.count > 0 && video && video->texture && !testPattern_;
  if (viewLight_.begin(slot, time, picture)) {
    drawViewLight(slot.cmd, matrices[0], scene, *video);
    viewLight_.end(slot.cmd, matrices[0]);
  }
  ControllerLight light = scene.controllerLight;
  if (drawn) {
    light.picture = viewLight_.lights();
    for (PictureLight& source : light.picture) source.colour = controllerLightTint(source.colour);
  }
  controllers_.record(slot.cmd, eyes, matrices, scene.controllers, light);
}

void SceneRenderer::drawViewLight(VkCommandBuffer cmd, const EyeMatrices& matrices,
                                  const FrameScene& scene, const VideoDraw& video) {
  const EyeData eye = eyeData(matrices, ViewLight::area, 0);
  plainEye_ = true;
  VideoDraw sample = video;
  sample.antiShimmer = AntiShimmer::Off;
  // Transparent over black: a keyed-out background contributes no light.
  drawVideo(cmd, eye, 0, sample,
            scene.clear == ClearMode::KeyGreen ? ClearMode::Transparent : scene.clear, 0);
  // Panels in front of the picture cover the same part of the view.
  for (const OverlayDraw& item : scene.overlays) {
    const auto* panel = std::get_if<PanelItem>(&item);
    if (!panel || !panel->curved || !panel->texture) continue;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kPanelOcclusion));
    pushEye(cmd, eye);
    drawPanel(cmd, *panel);
  }
}

void SceneRenderer::frameSubmitted(uint64_t value) {
  viewLight_.submitted();
  screenLight_.submitted(value);
  glow_.submitted(value);
  for (FrameParticipant* p : participants_)
    if (p) p->frameSubmitted(value);
}

void SceneRenderer::frameAbandoned() {
  viewLight_.abandoned();
  screenLight_.abandoned();
  glow_.abandoned();
  for (FrameParticipant* p : participants_)
    if (p) p->frameAbandoned();
  keyMask_.frameAbandoned();
}

void SceneRenderer::drawSky(VkCommandBuffer cmd, EyeData eye, const VkRect2D& area,
                            const VkRect2D& hole) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kBackground));
  pipelines_.bindTextures(cmd, &sky_, Pipelines::kSky);
  pushEye(cmd, eye);
  drawAround(cmd, area, hole);
}

void SceneRenderer::drawAurora(VkCommandBuffer cmd, const EyeData& eye, const AuroraScene& aurora,
                               const VkRect2D& area, const VkRect2D& hole) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kAurora));
  const Texture* light = screenLight_.maps();
  pipelines_.bindTextures(cmd, &auroraNoise_, Pipelines::kRepeat, light);
  pushEye(cmd, eye);
  pushDraw(cmd, auroraPush(aurora, light ? screenLight_.diffuseCorner() : nullptr));
  drawAround(cmd, area, hole);
}

void SceneRenderer::recordScreenLight(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                                      const EyeMatrices* matrices, const FrameScene& scene,
                                      const VideoDraw* video) {
  if (scene.environment != Environment::SteamVr || !scene.aurora.screenLight || !video ||
      !video->texture || video->format.projection != Projection::Flat || testPattern_ ||
      eyes.count < 1) {
    screenLight_.off();
    return;
  }
  const FlatPicture flat = flatPicture(*video);
  if (screenLight_.beginCapture(slot, &flat.look, sizeof flat.look)) {
    const VkRect2D area{{0, 0}, {ScreenLight::kSize, ScreenLight::kSize}};
    plainEye_ = true;
    drawVideo(slot.cmd, eyeData(flat.eye, area, 0), 0, flat.draw, ClearMode::Dark, 0.0f);
    screenLight_.endCapture(slot);
  }
  // The screen as it is: its corners, a section or (curved) three.
  const ScreenSurface surface = shownSurface(video->screen, video->shown);
  ScreenLight::Screen screen;
  screen.sections = surface.radius() > 0.0f ? 3 : 1;
  for (int i = 0; i <= screen.sections; ++i) {
    const float x = surface.width() * (static_cast<float>(i) / screen.sections - 0.5f);
    screen.top[i] = scene.floor.pointInRoom(surface.point(x, 0.5f * surface.height()));
    screen.bottom[i] = scene.floor.pointInRoom(surface.point(x, -0.5f * surface.height()));
  }
  Vec3 positions[2];
  for (int i = 0; i < eyes.count && i < 2; ++i) positions[i] = scene.floor.pointInRoom(matrices[i].position);
  screenLight_.drawMaps(slot.cmd, screen, positions, std::min(eyes.count, 2));
}

void SceneRenderer::recordPictureGlow(const GpuContext::FrameSlot& slot, const FrameScene& scene,
                                      const VideoDraw* video) {
  if (testPattern_) return;
  const std::optional<VideoDraw>& open = scene.video;
  if (scene.environment != Environment::Afterglow || !open || !open->texture ||
      open->format.projection != Projection::Flat) {
    glow_.forget();
    return;
  }
  // Its image not usable in this frame (recordFrame): the same picture,
  // kept for the next.
  if (!video || !video->texture) return;
  // Each glow texel averages sixteen capture texels, then eases over time,
  // and the light blurs it again, so nothing of the decoded frame's detail
  // survives anyway.
  const FlatPicture flat = flatPicture(*video);
  if (glow_.beginCapture(slot, &flat.look, sizeof flat.look)) {
    const VkRect2D area{{0, 0}, {PictureGlow::kCaptureSize, PictureGlow::kCaptureSize}};
    plainEye_ = true;
    drawVideo(slot.cmd, eyeData(flat.eye, area, 0), 0, flat.draw, ClearMode::Dark, 0.0f);
    glow_.endCapture(slot, scene.afterglow.seconds);
  }
  glow_.ease(slot.cmd, scene.afterglow.seconds);
  // The screen's light on the floor, at full strength: the eyes' draws
  // scale it (drawAfterglowLight).
  const ScreenSurface screen = shownSurface(video->screen, video->shown);
  const AfterglowLightPush floor = afterglowLightPush(scene.floor.origin.y, screen, 1.0f);
  glow_.lightFloor(slot.cmd, kDrawPushOffset, &floor, sizeof floor);
}

void SceneRenderer::drawAfterglow(VkCommandBuffer cmd, const EyeData& eye, const FrameScene& scene,
                                  const EyeFrame& eyes, const EyeMatrices* matrices, int index,
                                  const VkRect2D& area, const VkRect2D& hole) {
  Vec3 head;
  for (int i = 0; i < eyes.count; ++i) head = head + matrices[i].position * (1.0f / eyes.count);
  const Vec3 offset = scene.floor.directionInRoom(matrices[index].position - head);
  const AfterglowPush sky = afterglowPush(scene.afterglow, offset, eye.position[1]);
  if (afterglowHorizonOnly(scene.afterglow)) {
    // Only where the horizon's light reaches, and not where the opaque
    // screen will cover it: the rest stays as cleared.
    const AfterglowBand band = afterglowHorizonBand(matrices[index].orientation, eye.position[1], eye.tangents);
    const float width = static_cast<float>(area.extent.width), height = static_cast<float>(area.extent.height);
    const int32_t left = static_cast<int32_t>(band.left * width), top = static_cast<int32_t>(band.top * height);
    const int32_t right = static_cast<int32_t>(band.right * width), bottom = static_cast<int32_t>(band.bottom * height);
    if (right > left && bottom > top) {
      const VkRect2D part{{area.offset.x + left, area.offset.y + top},
                          {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}};
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kAfterglowHorizon));
      pushEye(cmd, eye);
      pushDraw(cmd, sky);
      vkCmdSetScissor(cmd, 0, 1, &part);
      drawAround(cmd, part, hole.extent.width ? intersection(hole, part) : VkRect2D{});
      vkCmdSetScissor(cmd, 0, 1, &area);
    }
  } else {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kAfterglow));
    pushEye(cmd, eye);
    pushDraw(cmd, sky);
    // All of it, also under the screen: a pixel there costs less than its
    // triangles drawn again for each side of a hole.
    vkCmdDraw(cmd, kAfterglowVertices, 1, 0, 0);
  }
  bool stars = false;
  const AfterglowStarsPush starsPush = afterglowStarsPush(scene.afterglow, stars);
  if (!stars) return;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kAfterglowStars));
  pushEye(cmd, eye);
  pushDraw(cmd, starsPush);
  vkCmdDraw(cmd, kAfterglowStars * 6, 1, 0, 0);
}

void SceneRenderer::drawAfterglowLight(VkCommandBuffer cmd, const EyeData& eye, const FrameScene& scene,
                                       const VideoDraw& video) {
  const Texture* glow = glow_.glow();
  const float light = glow_.light(scene.afterglow.seconds);
  if (!glow || light <= 0.0f || !video.texture || video.format.projection != Projection::Flat) return;
  const ScreenSurface screen = shownSurface(video.screen, video.shown);
  const float opacity = scene.clear == ClearMode::Transparent ? video.opacity / 100.0f : 1.0f;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kAfterglowLight));
  pipelines_.bindTextures(cmd, glow, Pipelines::kSky);
  pushEye(cmd, eye);
  pushDraw(cmd, afterglowLightPush(scene.floor.origin.y, screen, light * opacity));
  // The halo and the reflection read the glow, the pool its own light.
  const uint32_t halo = 108 * 6, reflection = 108 * 6, pool = kAfterglowLightVertices - halo - reflection;
  vkCmdDraw(cmd, halo + reflection, 1, 0, 0);
  const Texture* floor = glow_.floorLight();
  if (!floor) return;
  pipelines_.bindTextures(cmd, floor, Pipelines::kSky);
  vkCmdDraw(cmd, pool, 1, halo + reflection, 0);
}

void SceneRenderer::drawKeyMask(VkCommandBuffer cmd, const VideoDraw& v, ClearMode clear,
                                const EyeFrame& eyes, const EyeMatrices* matrices) {
  // As drawVideo() keys it.
  const SeeThrough& see = v.seeThrough;
  if (!v.texture || clear == ClearMode::Dark || v.format.projection == Projection::Flat ||
      see.packedAlpha || see.greenKey > 0 || !see.colourKey)
    return;
  const VideoSource src = videoSource(v.texture, direct_);
  const DirectFrame* yuv = src.yuv;
  if (yuv && yuv->hdr()) return;
  const uint32_t width = v.texture->width, height = v.texture->height;
  KeyMaskPush p{};
  p.frame[0] = static_cast<float>(width);
  p.frame[1] = static_cast<float>(height);
  p.frame[2] = static_cast<float>(KeyMask::texelsPer(width, height));
  p.frame[3] = see.packedKeyColour();
  // The cut fades in over up to 0.3 (colourAlpha()); the shrink reaches up
  // to 40 texels (its halo: beyond about 25 it eats into the subject), spill
  // removal up to 64 past it.
  p.key[0] = see.keyCut;
  p.key[1] = see.keySoft;
  p.key[2] = 40.0f * v.key.shrink / 100.0f;
  p.key[3] = 64.0f * v.key.spill / 100.0f;
  if (yuv) {
    for (int i = 0; i < 4; ++i) {
      p.yuv[i] = yuv->color().neutralRange[i];
      p.matrix[i] = yuv->color().matrix[i];
    }
  } else {
    p.matrix[0] = kImageKr;
    p.matrix[1] = kImageKb;
  }
  p.mode[0] = src.q08c >= 0 ? 2 : yuv ? 1 : 0;  // video.glsl's kSource...
  p.mode[1] = (yuv ? yuv->color().tvGamma : v.tvGamma) ? static_cast<uint32_t>(kTvGamma) : 0u;
  float stereo[4], fisheyeFov;
  stereoRect(v.format.stereo, 0, stereo);
  p.mode[2] = stereo[0] < 1.0f ? 1 : stereo[1] < 1.0f ? 2 : 0;
  p.mode[3] = static_cast<uint32_t>(
      surroundProjection(v.format, v.frameAspect * stereo[0] / stereo[1], fisheyeFov));
  // Without shrink or spill removal the mask is the same for every frame.
  const bool distances = p.key[2] > 0.0f || p.key[3] > 0.0f;
  const void* image = !distances ? nullptr
                      : yuv      ? static_cast<const void*>(yuv)
                                 : static_cast<const void*>(v.texture->shared);
  const uint64_t generation = !distances ? 0
                              : yuv      ? yuv->serial()
                              : v.texture->shared ? v.texture->shared->content()
                                                  : ++unsharedMasks_;
  KeyMask::Rect needs[2];
  const int count = distances && matrices && (p.mode[3] == 0 || p.mode[3] == 2)
                        ? keyMaskNeeds(v, eyes, matrices, p.mode[2] == 0, needs)
                        : 0;
  if (keyMask_.current(image, generation, p, needs, count, width, height)) return;

  auto push = [&] {
    vkCmdPushConstants(cmd, pipelines_.layout(),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
  };
  if (distances) {
    for (int i = 0; i < keyMask_.distanceCount(); ++i) {
      keyMask_.begin(cmd, 0, width, height, keyMask_.distance(i));
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.keyDistance(src.surround));
      if (src.tp10) direct_->bindTp10(cmd, pipelines_.tp10Layout(), *yuv);
      else if (src.q08c >= 0) pipelines_.bindQ08c(cmd, src.q08c, *v.texture);
      else pipelines_.bindTextures(cmd, v.texture, Pipelines::kVideoBase, yuv ? &yuv->chroma() : nullptr);
      push();
      vkCmdDraw(cmd, 3, 1, 0, 0);
      keyMask_.end(cmd);
    }
  }
  for (int i = 0; i < keyMask_.madeCount(); ++i) {
    keyMask_.begin(cmd, 1, width, height, keyMask_.made(i));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.keyReach());
    pipelines_.bindTextures(cmd, distances ? &keyMask_.distances() : nullptr, Pipelines::kVideoBase);
    push();
    vkCmdDraw(cmd, 3, 1, 0, 0);
    keyMask_.end(cmd);
  }
}

void SceneRenderer::drawVideo(VkCommandBuffer cmd, EyeData eye, int index, const VideoDraw& v,
                              ClearMode clear, float sharpen) {
  stereoRect(v.format.stereo, index, eye.stereo);
  uint32_t flags = 0;
  if (v.flip) flags |= kFlip;
  if (!v.mipmaps) flags |= kBaseLevel;
  if (v.look) flags |= kLook;
  if (v.photo) flags |= kPhoto;
  const VideoSource src = videoSource(v.texture, direct_);
  // A decoded frame: its planes, from their only level.
  const DirectFrame* yuv = src.yuv;
  if (yuv) flags |= kYuv | kBaseLevel;
  if (yuv ? yuv->color().tvGamma : v.tvGamma) flags |= kTvGamma;
  if (yuv && yuv->color().hlg) flags |= kHlg;
  const Pipelines::SamplerId sampler =
      v.mipmaps && !yuv ? Pipelines::kVideoTrilinear : Pipelines::kVideoBase;
  const Texture* chroma = yuv ? &yuv->chroma() : nullptr;
  // keyMask: with the colour key's mask (KeyMask) as set 1.
  auto bind = [&](VkPipeline pipeline, bool keyMask = false) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    if (src.tp10) {
      direct_->bindTp10(cmd, keyMask ? pipelines_.tp10KeyLayout() : pipelines_.tp10Layout(), *yuv,
                        keyMask);
      return;
    }
    if (src.q08c >= 0) pipelines_.bindQ08c(cmd, src.q08c, *v.texture);
    else pipelines_.bindTextures(cmd, v.texture, sampler, chroma);
    if (keyMask) pipelines_.bindKeyMask(cmd, src.q08c, keyMask_.set());
  };
  // The general pipelines.
  const MaskColours colours = v.seeThrough.maskColours;
  auto general = [&](bool screen, bool maskFirst, bool colourKey) {
    if (src.tp10) return pipelines_.tp10(screen, maskFirst, colours, colourKey, plainEye_);
    if (src.q08c >= 0)
      return pipelines_.q08c(src.q08c, screen, maskFirst, colours, colourKey, plainEye_);
    return pipeline(
        Pipelines::videoPipeline(screen, maskFirst, colours, colourKey, sharpen > 0.0f));
  };

  if (!v.texture) return;  // no picture yet, or none at all: nothing in its place
  if (v.format.projection == Projection::Flat) {
    // The shown part of this eye's part of the frame: as flat 3D shows one half.
    const float hidden[2] = {v.shown.hiddenX, v.shown.hiddenY};
    for (int k = 0; k < 2; ++k) {
      eye.stereo[2 + k] += hidden[k] * eye.stereo[k];
      eye.stereo[k] *= 1.0f - 2.0f * hidden[k];
    }
    const ScreenPush p = screenPush(v, clear, sharpen, flags, yuv);
    bind(yuv && yuv->hdr() ? pipelines_.screenHdr(src.tp10, sharpen > 0.0f, plainEye_)
                           : general(true, false, false));
    pushEye(cmd, eye);
    pushDraw(cmd, p);
    vkCmdDraw(cmd, 2 * 65, 1, 0, 0);
    return;
  }

  const SurroundPush p = surroundPush(eye, index, v, clear, sharpen, flags, yuv);
  // An HDR frame's surround is its general pipeline, unkeyed: mpv draws HDR
  // video a mask or key reads (VideoPlayer::setFrameRead), from its next frame.
  const bool hdr = yuv && yuv->hdr();
  // A colour key never has a packed mask (surroundPush()).
  const bool colourKey = (p.mode[1] & kColourKey) && !hdr;
  const bool maskFirst = (p.mode[1] & kPackedAlpha) && (p.mode[1] & (kKeyGreen | kAlphaOut));
  const VkPipeline own =
      hdr ? VK_NULL_HANDLE : surroundPipeline(v, src.surround, p, sharpen, maskFirst);
  bind(hdr   ? pipelines_.surroundHdr(src.tp10, sharpen > 0.0f, plainEye_)
       : own ? own
             : general(false, maskFirst, colourKey),
       colourKey);
  pushEye(cmd, eye);
  pushDraw(cmd, p);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

VkPipeline SceneRenderer::surroundPipeline(const VideoDraw& v, Pipelines::SurroundSource source,
                                           const SurroundPush& p, float sharpen,
                                           bool maskFirst) const {
  const uint32_t flags = p.mode[1];
  const int projection = static_cast<int>(p.mode[0]);
  // A common mode has a pipeline of its own: the full-size level with one
  // tap, no adjustments, no sharpening, a packed mask only with transparent
  // output, and a green screen (with shrink its own), with the colour
  // balance or the tone look without key green (whose cap is the general
  // ones'). The colour balance has its own, and the look its own with the
  // balance. The colour key has its own pipelines: for the common modes but
  // cubemaps, with the colour balance, without and with the look, for the
  // eye pass with a density map (each again with the mask read first, for a
  // mask that holds a shrink's reach), else general ones.
  const bool adjusted = v.adjust[0] != 0.0f || v.adjust[1] != 0.0f || v.adjust[2] != 0.0f;
  const bool balance = v.balance[0] != 0.0f || v.balance[1] != 0.0f || v.balance[2] != 0.0f;
  const bool commonMode =
      (flags & kBaseLevel) && p.mode[2] == 1 && !adjusted && sharpen <= 0.0f;
  if (flags & kColourKey) {
    if (commonMode && projection < 3 && !(flags & kKeyGreen))
      return pipelines_.keyed(source, plainEye_, v.look, v.key.shrink > 0);
    return VK_NULL_HANDLE;
  }
  if (!commonMode || (maskFirst && (flags & kKeyGreen)) ||
      ((flags & kChromaKey) && (balance || v.look) && (flags & kKeyGreen)))
    return VK_NULL_HANDLE;
  const auto family = projection >= 3   ? Pipelines::kCubemap
                      : projection == 2 ? Pipelines::kFisheye
                                        : Pipelines::kEquirect;
  const auto packed = v.seeThrough.maskColours == MaskColours::RedBlue ? Pipelines::kPackedRedBlue
                                                                       : Pipelines::kPackedMask;
  const auto cut = maskFirst            ? packed
                   : flags & kChromaKey ? (p.chroma[3] > 0.0f ? Pipelines::kGreenScreenShrink
                                                              : Pipelines::kGreenScreen)
                                        : Pipelines::kUncut;
  const auto finish = v.look  ? Pipelines::kLookBalanced
                      : balance ? Pipelines::kBalanced
                                : Pipelines::kAsItIs;
  // The other colours' cuts are made for fisheye alone, and shrink's not
  // for cubemaps or with the look: else the general one.
  return pipelines_.surround(family, source, cut, plainEye_, finish);
}

void SceneRenderer::drawOverlays(VkCommandBuffer cmd, const EyeData& eye,
                                 const EyeMatrices& matrices, const std::vector<OverlayDraw>& items,
                                 const float pointer[4]) {
  // Pushed once: the pipelines share the layout, so it stays for every draw.
  pushEye(cmd, eye);
  VkPipeline bound = VK_NULL_HANDLE;
  auto bind = [&](Pipelines::Id id) {
    if (bound == pipeline(id)) return;
    bound = pipeline(id);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound);
  };
  for (size_t k = 0; k < items.size(); ++k) {
    const OverlayDraw& item = items[k];
    if (const PanelItem* panel = std::get_if<PanelItem>(&item)) {
      if (!panel->texture) continue;
      // Only the panel with a pointed control is drawn by the pipeline that
      // draws it (with an unrated row's stars, by the one that draws them
      // too; while a value is held, the one that fades it); every other
      // panel and text by the plain one.
      bind(!panel->hover              ? Pipelines::kPanel
           : panel->hover->fade > 0   ? Pipelines::kPanelFaded
           : panel->hover->stars >= 0 ? Pipelines::kPanelStars
                                      : Pipelines::kPanelPointed);
      drawPanel(cmd, *panel);
    } else if (const QuadsItem* quads = std::get_if<QuadsItem>(&item)) {
      bind(Pipelines::kPointer);
      for (const Quad& q : quads->quads) drawPointer(cmd, q, 0, pointer);
    } else if (const LaserItem* laser = std::get_if<LaserItem>(&item)) {
      bind(Pipelines::kPointer);
      const Vec3 from = laser->from, to = laser->to;
      float color[4];
      for (int i = 0; i < 4; ++i) color[i] = pointer[i] * laser->opacity;
      // A flat strip that always faces the eye: an unlit tube looks the same.
      const Vec3 dir = normalize(to - from);
      const Vec3 side = cross(dir, normalize(matrices.position - from));
      if (length(side) >= 1e-4f) {
        const Vec3 offset = normalize(side) * 0.0008f;  // 1.6 mm wide
        drawPointer(cmd, {from - offset, from + offset, to - offset, to + offset}, kPointerBeam, color);
      }
      // The dot: a disc facing the eye, which an unlit sphere looks like.
      if (laser->dotRadius <= 0) continue;
      const Vec3 dot = laser->dot;
      const Vec3 toEye = matrices.position - dot;
      const float distance = length(toEye);
      if (distance > 1e-4f) {
        const Vec3 n = toEye * (1.0f / distance);
        const Vec3 up = std::abs(n.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        const float radius = laser->dotRadius * distance;
        const Vec3 a = normalize(cross(up, n)) * radius;
        const Vec3 b = normalize(cross(n, a)) * radius;
        drawPointer(cmd, {dot - a - b, dot + a - b, dot - a + b, dot + a + b}, kPointerDot, color);
      }
    } else if (const PreviewItem* preview = std::get_if<PreviewItem>(&item)) {
      // Not one GL still holds (record() did not acquire it).
      const Texture* t = preview->texture;
      if (!t || (t->shared && t->shared->inGl())) continue;
      bind(Pipelines::kPreview);
      drawPreview(cmd, static_cast<int>(eye.position[3]), *preview);
    }
  }
}

void SceneRenderer::drawPanel(VkCommandBuffer cmd, const PanelItem& panel) {
  PanelPush p{};
  uint32_t flags = 0;
  const Mat4 model = panel.curved ? panel.curved->model() : panel.model;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.model[r][c] = model.m[c * 4 + r];
  for (int i = 0; i < 4; ++i) p.uv[i] = panel.uv[i];
  p.shape[1] = 1.0f;
  if (panel.curved) {
    const CurvedPanel& c = *panel.curved;
    const float width = c.right - c.left, height = c.top - c.bottom;
    flags |= kPanelCurved;
    p.uv[0] = c.u0;
    p.uv[1] = c.u1;
    p.uv[2] = c.v0;
    p.uv[3] = c.v1;
    p.arc[0] = (c.left + c.u0 * width) / c.radius;
    p.arc[1] = (c.left + c.u1 * width) / c.radius;
    p.arc[2] = c.top - c.v0 * height;
    p.arc[3] = c.top - c.v1 * height;
    p.shape[0] = c.radius;
    p.shape[1] = c.pixelScale;
    p.lodBias = menuLodBias_;
  }
  if (panel.hover && panel.hover->fade > 0) {
    // kPanelFaded: the held row in hover, Magnify's scale in hoverClip.
    const PanelHover& h = *panel.hover;
    for (int i = 0; i < 4; ++i) p.hover[i] = h.rect[i];
    for (int i = 0; i < 4; ++i) p.hoverClip[i] = h.clip[i];
    p.shape[2] = h.radius;
    p.shape[3] = h.fade;
    flags |= uint32_t(std::clamp(h.scaleRadius, 0.0f, 255.0f)) << 8;
  } else if (panel.hover) {
    const PanelHover& h = *panel.hover;
    flags |= uint32_t(h.highlight) << 8 | uint32_t(h.shadow) << 16 | uint32_t(h.ink) << 24;
    flags |= uint32_t(std::lround(std::clamp(h.shown, 0.0f, 1.0f) * 31)) << 3;
    if (h.pressed) flags |= kPanelHoverPressed;
    if (h.ring) flags |= kPanelHoverRing;
    if (h.stars >= 0) p.shape[3] = h.stars;  // kPanelStars
    p.hoverFill = uint32_t(h.fill[0]) | uint32_t(h.fill[1]) << 8 | uint32_t(h.fill[2]) << 16 |
                  uint32_t(h.fill[3]) << 24;
    for (int i = 0; i < 4; ++i) p.hover[i] = h.rect[i];
    for (int i = 0; i < 4; ++i) p.hoverClip[i] = h.clip[i];
    p.shape[2] = h.radius;
  }
  p.opacity = panel.opacity;
  p.flags = flags;
  pipelines_.bindTextures(cmd, panel.texture, Pipelines::kCanvas);
  pushDraw(cmd, p);
  vkCmdDraw(cmd, panel.curved ? 2 * 65 : 4, 1, 0, 0);
}

void SceneRenderer::drawControllers(VkCommandBuffer cmd, const EyeData& eye, int index) {
  ControllerPass::Quad quads[ControllerPass::kControllers];
  const int count = controllers_.quads(index, quads);
  if (count == 0) return;
  pushEye(cmd, eye);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(Pipelines::kPanel));
  for (int i = 0; i < count; ++i) {
    PanelItem item;
    item.texture = &controllers_.texture();
    item.model = quads[i].model;
    std::copy(std::begin(quads[i].uv), std::end(quads[i].uv), item.uv);
    item.opacity = quads[i].opacity;
    drawPanel(cmd, item);
  }
}

void SceneRenderer::drawPointer(VkCommandBuffer cmd, const Quad& corners, uint32_t flags,
                                const float color[4]) {
  PointerPush p{};
  for (int i = 0; i < 4; ++i) {
    p.corners[i][0] = corners[i].x;
    p.corners[i][1] = corners[i].y;
    p.corners[i][2] = corners[i].z;
    p.corners[i][3] = 1.0f;
    p.color[i] = color[i];
  }
  p.mode[0] = flags;
  pushDraw(cmd, p);
  vkCmdDraw(cmd, 4, 1, 0, 0);
}

void SceneRenderer::drawPreview(VkCommandBuffer cmd, int eye, const PreviewItem& preview) {
  PreviewPush p{};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.model[r][c] = preview.model.m[c * 4 + r];
  stereoRect(preview.format.stereo, preview.stereo ? eye : 0, p.picture);
  uint32_t flags = 0;
  if (preview.flip) flags |= kPreviewFlip;
  if (preview.format.projection != Projection::Flat) {
    flags |= kPreviewSurround;
    const Texture& t = *preview.texture;
    const float eyeAspect = static_cast<float>(t.width) * p.picture[0] /
                            (static_cast<float>(t.height) * p.picture[1]);
    p.mode[0] = static_cast<uint32_t>(surroundProjection(preview.format, eyeAspect, p.view[2]));
  }
  p.view[0] = preview.radius;
  p.view[1] = preview.halfAngle;
  p.view[3] = preview.opacity;
  p.mode[1] = flags;
  pipelines_.bindTextures(cmd, preview.texture, Pipelines::kVideoBase);
  pushDraw(cmd, p);
  // Curved: kColumns columns between pairs of vertices, as preview.vert counts them.
  constexpr uint32_t kPreviewColumns = 16;
  vkCmdDraw(cmd, preview.radius > 0 ? 2 * (kPreviewColumns + 1) : 4, 1, 0, 0);
}

bool SceneRenderer::readTimes(const GpuContext::FrameSlot& slot, GpuTimes& times) {
  if (slot.timestampsWritten < kCount) return false;
  uint64_t ticks[GpuContext::kTimestamps];
  if (!gpu_->readTimestamps(slot, ticks)) return false;
  const double ms = gpu_->caps().timestampPeriod * 1e-6;
  auto span = [&](Timestamp a, Timestamp b) {
    // Masked to the valid bits, a counter may wrap between two of them.
    return ticks[b] >= ticks[a] ? static_cast<double>(ticks[b] - ticks[a]) * ms : 0.0;
  };
  times.upload = span(kStart, kUploaded);
  times.keyMask = span(kUploaded, kKeyMaskDone);
  times.light = span(kKeyMaskDone, kLightDone);
  times.eye[0] = span(kLightDone, kEye0Done);
  times.eye[1] = span(kEye0Done, kEye1Done);
  times.mirror = span(kEye1Done, kEnd);
  times.frame = span(kStart, kEnd);
  return true;
}
