// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_reuse.h"

#include "controller_bounds.h"
#include "platform.h"
#include "texture.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace {

// How far the head may have turned since the frame was drawn: 0.15° is about
// five pixels of a 3780 pixel eye image, and that much of the view's edge is
// all reprojection cannot fill. Looking around is faster than this from one
// refresh to the next (18°/s at 120 Hz), so those frames are all drawn.
constexpr float kMaxTurn = 0.15f * 3.14159265f / 180.0f;
// How far anything in the picture may be from where a drawn frame would
// show it, for what reprojection does not follow (the eyes' places, the
// stereo correction, a zoomed view): 0.02° is under a pixel of a 3780 pixel
// eye image, and half an 8K video's. On a PC less, for sharper headsets.
constexpr float kMaxShift = (kStandaloneHeadset ? 0.02f : 0.015f) * 3.14159265f / 180.0f;
// The gaze may have moved by this fraction of the sharp area's size.
constexpr int kGazeFraction = 8;
// An eye moves steadily if its last step and the one predicted next each
// differ from the step before by no more than this (meters a refresh). A
// sudden stop or turn or an unsteady track is not followed further.
constexpr float kSteadyStep = 0.00006f;

bool same(Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
bool same(const float* a, const float* b, int count) { return std::equal(a, a + count, b); }

bool same(const ScreenPlacement& a, const ScreenPlacement& b) {
  return same(a.anchorPosition, b.anchorPosition) && same(a.anchorRotation.m, b.anchorRotation.m, 16) &&
         a.turn == b.turn && a.size == b.size && a.zoom == b.zoom && a.mountWidth == b.mountWidth;
}

bool same(const SeeThrough& a, const SeeThrough& b) {
  return a.packedAlpha == b.packedAlpha && a.maskColours == b.maskColours && a.greenKey == b.greenKey &&
         a.colourKey == b.colourKey && same(a.keyColour, b.keyColour, 3) && a.keyCut == b.keyCut &&
         a.keySoft == b.keySoft && a.picking == b.picking;
}

// How much more than the head a surround picture's parts turn in the view,
// at most: 1 unless it is zoomed (surround.frag scales the view's tangents
// by 1 / zoom, so the picture is not fixed in the room then).
float magnification(const VideoDraw& v) {
  if (v.format.projection == Projection::Flat || !(v.screen.zoom > 0)) return 1;
  return std::max(v.screen.zoom, 1 / v.screen.zoom);
}

// How far (radians, at most) a changed stereo correction moves the picture
// in an eye; more than kMaxShift if it cannot be told. The correction
// follows the eyes' positions and the focus distance, which never hold
// still. The shader (surround.frag) shows the picture on a sphere of the
// focus distance around the camera, seen from the viewer's place: only that
// place in the sphere's radii counts. For a point p on the unit sphere,
// moving the eye x at velocity d turns the sightline at |d cross u|, with
// u = (p - x) / |p - x|². Since |p| = 1, |(1 - |x|²) u - x| = 1.
// So the rate is at most (|d| + |d cross x|) / (1 - |x|²). Along the
// straight segment the cross product is constant and the farthest eye
// from the centre is an endpoint. This counts less shift for motion
// towards the nearest point: that point doesn't turn at all.
float shift(const EyeCorrection& a, const EyeCorrection& b, float magnified) {
  constexpr float kUnknown = 2 * kMaxShift;
  if (a.on != b.on) return kUnknown;
  if (!a.on) return 0;
  if (!(a.distance > 0 && b.distance > 0)) return kUnknown;
  const Vec3 from = (a.viewer - a.camera) * (1.0f / a.distance);
  const Vec3 to = (b.viewer - b.camera) * (1.0f / b.distance);
  const float r2 = std::max(dot(from, from), dot(to, to));
  if (!(r2 < 0.95f * 0.95f)) return kUnknown;
  const Vec3 d = to - from;
  return (length(d) + length(cross(d, from))) * magnified / (1.0f - r2);
}

// The nearest the flat screen can be to an eye (meters): the screen's plane,
// or the upright cylinder a curved one is part of (ScreenSurface).
float screenDistance(const ScreenPlacement& s, Vec3 eye) {
  const Vec3 o = transformDir(transposedRotation(s.rotation()), eye - s.anchorPosition);
  if (s.size.curve <= 1e-3f) return std::abs(o.z + s.size.distance);
  const float radius = s.size.distance / s.size.curve;
  return std::abs(radius - std::hypot(o.x, o.z - (radius - s.size.distance)));
}

// Every field but the correction and letterboxRow: like the room lighting,
// a new sampling hint takes effect at the next draw without forcing one.
bool same(const VideoDraw& a, const VideoDraw& b) {
  return a.texture == b.texture && a.format.projection == b.format.projection &&
         a.format.stereo == b.format.stereo && a.format.packing == b.format.packing &&
         a.frameAspect == b.frameAspect && a.flip == b.flip && same(a.screen, b.screen) &&
         same(a.adjust, b.adjust, 3) && a.tvGamma == b.tvGamma && a.photo == b.photo &&
         same(a.balance, b.balance, 3) && a.opacity == b.opacity && a.mipmaps == b.mipmaps &&
         a.antiShimmer == b.antiShimmer && a.look == b.look && a.sharpen == b.sharpen &&
         same(a.seeThrough, b.seeThrough) && a.key == b.key && a.shown == b.shown;
}

// The images are shown again with the fields of view they were drawn for,
// so another field of view only moves the view's edges, as a turn does. An
// edge may differ by what a turn of kMaxTurn moves it: a tangent changes by
// at most twice the angle, out to 45° off the axis.
bool sameView(const EyeMatrices& a, const EyeMatrices& b) {
  const float limit = 2 * kMaxTurn;
  return std::abs(a.tanLeft - b.tanLeft) <= limit && std::abs(a.tanRight - b.tanRight) <= limit &&
         std::abs(a.tanUp - b.tanUp) <= limit && std::abs(a.tanDown - b.tanDown) <= limit;
}

// The angle between two orientations (radians), for small ones.
float turn(const EyeMatrices& a, const EyeMatrices& b) {
  // Two unit quaternions an angle t apart differ by 2 sin(t / 4) in length
  // (q and -q are one orientation), which for a small t is t / 2. The cosine
  // from their dot product cannot tell such angles apart in single precision.
  const Quat& p = a.orientation;
  const Quat& q = b.orientation;
  const float s = p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0 ? -1.0f : 1.0f;
  const float dx = p.x - s * q.x, dy = p.y - s * q.y, dz = p.z - s * q.z, dw = p.w - s * q.w;
  return 2 * std::sqrt(dx * dx + dy * dy + dz * dz + dw * dw);
}

// The Frame's seek preview and its placeholder are canvases: their uploads
// ask for a frame like the menu's. A preview drawn by GL has no such signal.
bool comparable(const FrameScene& scene) {
  if (scene.showFoveation) return false;
  if (scene.video && scene.video->photo && !(scene.video->texture && scene.video->texture->shared))
    return false;
  for (const OverlayDraw& item : scene.overlays) {
    const auto* p = std::get_if<PreviewItem>(&item);
    if (p && (!p->texture || p->texture->shared)) return false;
  }
  return true;
}

// --- What is over the picture ---
//
// Reprojection turns the drawn images with the head as if all they show
// were far away, so what is near is seen from where the eyes were when it
// was drawn. Each thing over the picture may be off by kMaxShift in an eye,
// its own movement and the eye's together.

// The hands are never as still as the rest: a controller, and the pointer's
// beam where it is not on a menu, may be this far from where a drawn frame
// would show them. 0.1° is 0.7 mm of a controller at arm's length and under
// four pixels, for one refresh while a video plays: less than a held hand
// trembles, and nothing is aimed with them. Where the beam meets a menu, its
// end and its dot, has kMaxShift like everything else, so pointing at a
// control moves as it does in drawn frames.
constexpr float kHandShift = 0.1f * 3.14159265f / 180.0f;
// Beyond the view's edge by this much (a tangent, 2°), something is out of
// it in the drawn frame and in the one to show: more than the head turns
// between them and than the pointer's dot is wide.
constexpr float kOutside = 0.035f;
// Nothing nearer the eye than this is drawn (ControllerPass), meters.
constexpr float kNearest = 0.02f;
// The menu's light on the controllers eases toward its colour for good: a
// channel within this, under a step of what the plastic then shows.
constexpr float kLightSlack = 0.004f;

// The eyes of the frame to show.
struct Eyes {
  const EyeMatrices* now = nullptr;
  int count = 0;
  Mat4 toEye[2];    // local space into each eye's, without its position
  float moved = 0;  // the farthest one is from where the drawn frame had it, meters

  // From the nearer eye, meters.
  float distance(Vec3 point) const {
    float nearest = length(point - now[0].position);
    for (int i = 1; i < count; ++i) nearest = std::min(nearest, length(point - now[i].position));
    return nearest;
  }
  // What these eyes do not see, the drawn frame's did not either: they have
  // moved by less than kOutside is wide at the nearest anything is drawn.
  bool steady() const { return moved <= kOutside * kNearest; }
  // Neither eye sees any of the line from a to b: both ends are behind it,
  // or beyond the same edge of its view.
  bool unseen(Vec3 a, Vec3 b) const {
    for (int i = 0; i < count; ++i) {
      const EyeMatrices& e = now[i];
      const Vec3 p = transformDir(toEye[i], a - e.position), q = transformDir(toEye[i], b - e.position);
      const float pz = -p.z, qz = -q.z;  // ahead of the eye
      const float left = e.tanLeft - kOutside, right = e.tanRight + kOutside;
      const float down = e.tanDown - kOutside, up = e.tanUp + kOutside;
      if (!((pz <= 0 && qz <= 0) || (p.x < left * pz && q.x < left * qz) ||
            (p.x > right * pz && q.x > right * qz) || (p.y < down * pz && q.y < down * qz) ||
            (p.y > up * pz && q.y > up * qz)))
        return false;
    }
    return true;
  }
};

// Something no part of which moved farther than `moved` (meters) or is
// nearer an eye than `distance`: Same if all of it is seen within `shift`
// of where the drawn frame shows it, Move if the eyes alone moved too far
// for that, else `reason`.
FrameReuse::Reason placed(const Eyes& eyes, float moved, float distance, FrameReuse::Reason reason,
                          float shift = kMaxShift) {
  const float allowed = shift * distance;
  if (eyes.moved > allowed) return FrameReuse::Move;
  return moved + eyes.moved <= allowed ? FrameReuse::Same : reason;
}
// A point drawn at `was` that is now at `is`.
FrameReuse::Reason placed(const Eyes& eyes, Vec3 was, Vec3 is, FrameReuse::Reason reason) {
  return placed(eyes, length(is - was), eyes.distance(is), reason);
}

bool same(const PanelHover& a, const PanelHover& b) {
  return same(a.rect, b.rect, 4) && a.radius == b.radius && same(a.clip, b.clip, 4) &&
         std::equal(a.fill, a.fill + 4, b.fill) && a.highlight == b.highlight && a.shadow == b.shadow &&
         a.ink == b.ink && a.pressed == b.pressed && a.ring == b.ring && a.stars == b.stars &&
         a.shown == b.shown && a.fade == b.fade && a.scaleRadius == b.scaleRadius;
}

bool same(const CurvedPanel& a, const CurvedPanel& b) {
  return same(a.axis, b.axis) && same(a.orientation.m, b.orientation.m, 16) && a.radius == b.radius &&
         a.left == b.left && a.right == b.right && a.top == b.top && a.bottom == b.bottom &&
         a.u0 == b.u0 && a.u1 == b.u1 && a.v0 == b.v0 && a.v1 == b.v1 && a.pixelScale == b.pixelScale &&
         a.scale == b.scale;
}

// The nearest a menu panel can be to an eye: its whole cylinder's surface.
float panelDistance(const Eyes& eyes, const CurvedPanel& panel) {
  float nearest = 1e9f;
  for (int i = 0; i < eyes.count; ++i) {
    const Vec3 o = transformDir(transposedRotation(panel.orientation), eyes.now[i].position - panel.axis);
    nearest = std::min(nearest, std::abs(panel.radius * panel.scale - std::hypot(o.x, o.z)));
  }
  return nearest;
}

// The nearest point of a flat panel (the unit quad through `model`) to an eye.
float quadDistance(const Eyes& eyes, const Mat4& model) {
  const Vec3 centre = transformPoint(model, {}), across = transformDir(model, {1, 0, 0}),
             along = transformDir(model, {0, 1, 0});
  float nearest = 1e9f;
  for (int i = 0; i < eyes.count; ++i) {
    const Vec3 from = eyes.now[i].position - centre;
    const float w = dot(across, across), h = dot(along, along);
    const float u = w > 0 ? std::clamp(dot(from, across) / w, -0.5f, 0.5f) : 0;
    const float v = h > 0 ? std::clamp(dot(from, along) / h, -0.5f, 0.5f) : 0;
    nearest = std::min(nearest, length(from - across * u - along * v));
  }
  return nearest;
}

// The nearest point of the line from a to b to an eye.
float lineDistance(const Eyes& eyes, Vec3 a, Vec3 b) {
  const Vec3 line = b - a;
  const float squared = dot(line, line);
  float nearest = 1e9f;
  for (int i = 0; i < eyes.count; ++i) {
    const Vec3 from = eyes.now[i].position - a;
    const float t = squared > 0 ? std::clamp(dot(from, line) / squared, 0.0f, 1.0f) : 0;
    nearest = std::min(nearest, length(from - line * t));
  }
  return nearest;
}

FrameReuse::Reason comparePreview(const Eyes& eyes, const PreviewItem& a, const PreviewItem& d,
                                 VkImage image) {
  if (a.texture != d.texture || a.texture->image != image || a.opacity != d.opacity ||
      a.stereo != d.stereo || a.flip != d.flip || a.format.projection != d.format.projection ||
      a.format.stereo != d.format.stereo || a.format.packing != d.format.packing ||
      a.radius != d.radius || a.halfAngle != d.halfAngle || !same(a.model.m, d.model.m, 16))
    return FrameReuse::Menu;
  // Even the ends of the curved preview are at least this far forward
  // (preview.vert). The strip's model also scales the radius.
  const Vec3 forward = normalize(transformDir(a.model, {0, 0, -1}));
  const Vec3 edge = transformPoint(a.model, {0, 0, -a.radius * std::cos(a.halfAngle)});
  float nearest = 1e9f;
  for (int i = 0; i < eyes.count; ++i)
    nearest = std::min(nearest, dot(edge - eyes.now[i].position, forward));
  return placed(eyes, 0, nearest, FrameReuse::Menu);
}

// `image`: the drawn panel's canvas's, as it was then.
FrameReuse::Reason comparePanel(const Eyes& eyes, const PanelItem& a, const PanelItem& d, VkImage image) {
  if (a.withNextFrame && d.withNextFrame) return FrameReuse::Same;
  if (a.texture != d.texture || (a.texture ? a.texture->image : VK_NULL_HANDLE) != image ||
      a.opacity != d.opacity || !same(a.uv, d.uv, 4) || a.hover.has_value() != d.hover.has_value() ||
      (a.hover && !same(*a.hover, *d.hover)) || a.curved.has_value() != d.curved.has_value())
    return FrameReuse::Menu;
  if (!a.texture) return FrameReuse::Same;  // not drawn
  if (a.curved) {
    if (!same(*a.curved, *d.curved)) return FrameReuse::Menu;
    return placed(eyes, 0, panelDistance(eyes, *a.curved), FrameReuse::Menu);
  }
  // Text before the eyes follows the head: no point of it moved farther
  // than its corners.
  const Vec3 corners[4] = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {-0.5f, 0.5f, 0}, {0.5f, 0.5f, 0}};
  float moved = 0;
  for (const Vec3 corner : corners)
    moved = std::max(moved, length(transformPoint(a.model, corner) - transformPoint(d.model, corner)));
  return placed(eyes, moved, quadDistance(eyes, a.model), FrameReuse::Menu);
}

FrameReuse::Reason compareQuad(const Eyes& eyes, const Quad& a, const Quad& d) {
  for (size_t i = 0; i < a.size(); ++i) {
    const FrameReuse::Reason reason = placed(eyes, d[i], a[i], FrameReuse::Menu);
    if (reason != FrameReuse::Same) return reason;
  }
  return FrameReuse::Same;
}

FrameReuse::Reason compareQuads(const Eyes& eyes, const QuadsItem& a, const QuadsItem& d) {
  if (a.quads.size() != d.quads.size() || a.opacity != d.opacity) return FrameReuse::Menu;
  for (size_t i = 0; i < a.quads.size(); ++i) {
    const FrameReuse::Reason reason = compareQuad(eyes, a.quads[i], d.quads[i]);
    if (reason != FrameReuse::Same) return reason;
  }
  return FrameReuse::Same;
}

FrameReuse::Reason compareLaser(const Eyes& eyes, const LaserItem& a, const LaserItem& d) {
  const auto unseen = [&](const LaserItem& l) {
    return eyes.unseen(l.from, l.to) && (l.dotRadius <= 0 || eyes.unseen(l.dot, l.dot));
  };
  if (eyes.steady() && unseen(a) && unseen(d)) return FrameReuse::Same;  // in neither frame
  if (a.opacity != d.opacity || a.dotRadius != d.dotRadius) return FrameReuse::Hands;
  // The beam is the hand's: no point of it moved farther than its ends.
  const FrameReuse::Reason beam =
      placed(eyes, std::max(length(a.from - d.from), length(a.to - d.to)),
             lineDistance(eyes, a.from, a.to), FrameReuse::Hands, kHandShift);
  if (beam != FrameReuse::Same || !(a.dotRadius > 0)) return beam;
  // On a menu, its end there and its dot are what is aimed.
  const FrameReuse::Reason end = placed(eyes, d.to, a.to, FrameReuse::Hands);
  return end != FrameReuse::Same ? end : placed(eyes, d.dot, a.dot, FrameReuse::Hands);
}

// An eye sees some of the controller: else it is not drawn (ControllerPass).
bool seen(const Eyes& eyes, const ControllerItem& c) {
  if (!(c.opacity > 0) || !c.model) return false;
  for (int i = 0; i < eyes.count; ++i) {
    EyeMatrices wide = eyes.now[i];
    wide.tanLeft -= kOutside;
    wide.tanRight += kOutside;
    wide.tanDown -= kOutside;
    wide.tanUp += kOutside;
    const ControllerModel& m = *c.model;
    SeenBox box;
    if (seenBounds(c.pose, {m.low, m.high, m.centre, m.radius}, wide, kNearest, box)) return true;
  }
  return false;
}

// How much two places differ in what they do to a direction, at most (the
// size of the difference of their first three columns).
float turned(const Mat4& a, const Mat4& b) {
  float squared = 0;
  for (int k = 0; k < 12; ++k) squared += (a.m[k] - b.m[k]) * (a.m[k] - b.m[k]);
  return std::sqrt(squared);
}

// How far any part of a controller is from where it was drawn, at most
// (meters): its sphere's centre moved, its parts turned around that (two
// unscaled places an angle apart differ by that angle times the square root
// of 2), and a part that moves in the hand (a trigger, a stick) went with
// its node.
float controllerMoved(const ControllerItem& a, const ControllerItem& d) {
  const ControllerModel& model = *a.model;
  float part = 0;
  for (size_t i = 0; i < a.nodes.size(); ++i) {
    const Mat4& is = a.nodes[i];
    const Mat4& was = d.nodes[i];
    if (same(is.m, was.m, 16)) continue;
    part = std::max(part, turned(is, was) * model.reach +
                              length(Vec3{is.m[12] - was.m[12], is.m[13] - was.m[13], is.m[14] - was.m[14]}));
  }
  return length(transformPoint(a.pose, model.centre) - transformPoint(d.pose, model.centre)) +
         model.radius * turned(a.pose, d.pose) * 0.70710678f + part;
}

FrameReuse::Reason compareController(const Eyes& eyes, const ControllerItem& a, const ControllerItem& d) {
  const auto held = [](const ControllerItem& c) { return c.opacity > 0 && c.model; };
  if (!held(a) && !held(d)) return FrameReuse::Same;  // not drawn
  const bool shown = seen(eyes, a), drawn = seen(eyes, d);
  if (eyes.steady() && !shown && !drawn) return FrameReuse::Same;  // in neither frame
  if (shown != drawn || a.model != d.model || a.opacity != d.opacity || a.visible != d.visible ||
      a.nodes.size() != d.nodes.size())
    return FrameReuse::Hands;
  const ControllerModel& model = *a.model;
  const Vec3 is = transformPoint(a.pose, model.centre);
  const float nearest = std::max(eyes.distance(is) - model.radius, kNearest);
  return placed(eyes, controllerMoved(a, d), nearest, FrameReuse::Hands, kHandShift);
}

bool same(const ControllerLight& a, const ControllerLight& b) {
  return same(a.centre, b.centre) && same(a.right, b.right) && same(a.up, b.up) &&
         a.halfWidth == b.halfWidth && a.halfHeight == b.halfHeight &&
         std::abs(a.colour.x - b.colour.x) <= kLightSlack &&
         std::abs(a.colour.y - b.colour.y) <= kLightSlack &&
         std::abs(a.colour.z - b.colour.z) <= kLightSlack;
}

}  // namespace

// What is over the picture is what the last drawn frame shows there, or
// the first reason found that it is not.
FrameReuse::Reason FrameReuse::compareOverlays(const Frame& f) const {
  const FrameScene& scene = *f.scene;
  const Drawn& d = *last_;
  if (scene.overlays.size() != d.overlays.size()) return Menu;
  const auto held = [](const ControllerItem& c) { return c.opacity > 0; };
  if (scene.overlays.empty() &&
      std::none_of(std::begin(scene.controllers), std::end(scene.controllers), held) &&
      std::none_of(std::begin(d.controllers), std::end(d.controllers), held))
    return Same;
  // A canvas drawn on since may be one of these.
  if (f.uploads) return Menu;
  Eyes eyes;
  eyes.now = f.eyes;
  eyes.count = d.eyeCount;
  for (int i = 0; i < eyes.count; ++i) {
    eyes.toEye[i] = transposedRotation(rotation(f.eyes[i].orientation));
    eyes.moved = std::max(eyes.moved, length(f.eyes[i].position - d.eyes[i].position));
  }
  bool coloured = false;  // in the pointer's colour
  for (size_t i = 0; i < scene.overlays.size(); ++i) {
    const OverlayDraw& a = scene.overlays[i];
    const OverlayDraw& b = d.overlays[i];
    if (a.index() != b.index()) return Menu;
    Reason reason = Overlays;
    if (const PanelItem* panel = std::get_if<PanelItem>(&a)) {
      reason = comparePanel(eyes, *panel, std::get<PanelItem>(b), d.images[i]);
    } else if (const auto* preview = std::get_if<PreviewItem>(&a)) {
      reason = comparePreview(eyes, *preview, std::get<PreviewItem>(b), d.images[i]);
    } else if (const QuadsItem* quads = std::get_if<QuadsItem>(&a)) {
      reason = compareQuads(eyes, *quads, std::get<QuadsItem>(b));
      coloured = true;
    } else if (const auto* marker = std::get_if<SeatMarker>(&a)) {
      const auto& drawn = std::get<SeatMarker>(b);
      if (marker->style != drawn.style) return Menu;
      reason = compareQuad(eyes, marker->corners, drawn.corners);
      coloured = true;
    } else if (const LaserItem* laser = std::get_if<LaserItem>(&a)) {
      reason = compareLaser(eyes, *laser, std::get<LaserItem>(b));
      coloured = true;
    }
    if (reason != Same) return reason;
  }
  if (coloured && !same(scene.pointer, d.pointer, 4)) return Menu;
  bool lit = false;
  for (int i = 0; i < ControllerPass::kControllers; ++i) {
    const Reason reason = compareController(eyes, scene.controllers[i], d.controllers[i]);
    if (reason != Same) return reason;
    lit = lit || seen(eyes, scene.controllers[i]);
  }
  return !lit || same(scene.controllerLight, d.light) ? Same : Menu;
}

const char* FrameReuse::reasonName(Reason reason) {
  static const char* const names[kReasons] = {"same",  "off",  "overlays", "menu", "hands", "picture",
                                              "scene", "focus", "view",    "turn", "move",  "gaze",
                                              "age"};
  return names[reason];
}

FrameReuse::Reason FrameReuse::compare(const Frame& f) {
  if (!enabled_ || !last_ || !f.scene || !f.mapsKnown) return Off;
  const FrameScene& scene = *f.scene;
  const Drawn& d = *last_;
  if (!comparable(scene)) return Overlays;
  if (f.picture != d.picture || f.onPicture != d.onPicture) return Picture;
  if (scene.clear != d.clear || scene.environment != d.environment || scene.video.has_value() != d.video.has_value() ||
      f.alphaBlend != d.alphaBlend || f.eyeCount != d.eyeCount || f.targets != d.targets || f.maps != d.maps)
    return Scene;
  if (scene.video && !same(*scene.video, *d.video)) return Scene;
  const bool floor = scene.environment == Environment::SteamVr;
  const RoomAsset* room = roomAsset(scene.environment);
  // Moved by a recenter, the app's or the runtime's.
  if (scene.environment != Environment::None &&
      (scene.floor.localToRoom.y != d.floor.localToRoom.y || scene.floor.localToRoom.w != d.floor.localToRoom.w))
    return Scene;
  if ((floor || room) && !same(scene.floor.origin, d.floor.origin))
    return Scene;
  if (const Reason over = compareOverlays(f); over != Same) return over;
  // What reprojection does not follow has kMaxShift between it, per eye: the
  // stereo correction's change, and a zoomed picture turning in the view by
  // more than the head does.
  const float magnified = scene.video ? magnification(*scene.video) : 1;
  float shifted[2] = {0, 0};
  for (int i = 0; scene.video && i < 2; ++i) {
    shifted[i] = shift(scene.video->correction.eyes[i], d.video->correction.eyes[i], magnified);
    if (shifted[i] > kMaxShift) return Focus;
  }
  // (Drawn only with a picture.)
  const bool flat = scene.video && scene.video->texture &&
                    scene.video->format.projection == Projection::Flat;
  for (int i = 0; i < d.eyeCount; ++i) {
    if (!sameView(f.eyes[i], d.eyes[i])) return View;
    const float turned = turn(f.eyes[i], d.eyes[i]);
    if (turned > kMaxTurn || shifted[i] + (magnified - 1) * turned > kMaxShift) return Turn;
    // Bound parallax by the nearest surface. A surround picture's stereo
    // correction is compared above.
    float nearest = std::numeric_limits<float>::infinity();
    if (flat)
      nearest = std::min(screenDistance(scene.video->screen, f.eyes[i].position),
                         screenDistance(scene.video->screen, d.eyes[i].position));
    if (floor)
      nearest = std::min({nearest, std::abs(f.eyes[i].position.y - d.floor.origin.y),
                          std::abs(d.eyes[i].position.y - d.floor.origin.y)});
    const float moved = length(f.eyes[i].position - d.eyes[i].position);
    if (moved > kMaxShift * nearest) return Move;
    // A headrest may be out of view in only one of the two frames. Either
    // bound suffices, but it must cover both the drawn and current view.
    if (room && moved > 0) {
      const float visible = clearance_[i].parallaxDistance(*room, scene.floor, f.eyes[i], d.eyes[i]);
      if (moved > kMaxShift * visible &&
          (moved > kMaxShift * room->clearance(scene.floor, f.eyes[i]) ||
           moved > kMaxShift * room->clearance(d.floor, d.eyes[i])))
        return Move;
    }
  }
  // A gaze change can wait one refresh (DrawAhead::judged). Neither eye's motion can.
  for (int i = 0; i < d.eyeCount; ++i) {
    if (std::abs(f.mapOffset[i].x - d.mapOffset[i].x) * kGazeFraction > static_cast<int>(f.sharp[i].width) ||
        std::abs(f.mapOffset[i].y - d.mapOffset[i].y) * kGazeFraction > static_cast<int>(f.sharp[i].height))
      return Gaze;
  }
  // A frame drawn ahead (draw_ahead.h) was drawn for this frame's display
  // time, as the runtime predicted it a frame before.
  return f.displayTime > d.displayTime - kAheadSlack && f.displayTime <= d.until ? Same : Age;
}

bool FrameReuse::movingFast(const Frame& f) const {
  if (!last_ || f.eyeCount != last_->eyeCount) return false;
  // Judge the step at a fixed distance, independent of nearby scenery.
  constexpr float referenceDistance = 1.0f;
  for (int i = 0; i < f.eyeCount; ++i) {
    const EyeMatrices& previous = last_->eyes[i];
    if (turn(f.eyes[i], previous) > kMaxTurn ||
        length(f.eyes[i].position - previous.position) > kMaxShift * referenceDistance)
      return true;
  }
  return false;
}

double FrameReuse::pictureInterval() const {
  const double* t = pictureTimes_;
  const double interval = (t[kSteadyPictures] - t[0]) / kSteadyPictures;
  if (!(interval > 0) || interval > kFilmInterval) return 0;
  // At 120 Hz a 30 fps picture can last three or five refreshes instead
  // of four. One refresh is already a quarter of the nominal interval,
  // and the measured mean needn't be exactly four. Allow a third, capped
  // at a quarter of the longest film interval to reject larger gaps.
  const double tolerance = std::min(kFilmInterval / 4, interval / 3);
  for (int i = 1; i <= kSteadyPictures; ++i)
    if (std::abs(t[i] - t[i - 1] - interval) > tolerance) return 0;
  return interval;
}

float FrameReuse::roomLead(const Frame& f, const EyeMatrices* previous, double period, bool drawing) {
  const FrameScene& scene = *f.scene;
  const RoomAsset* room = roomAsset(scene.environment);
  if (!room || !scene.overlays.empty() || scene.controllersDrawn()) return 0;
  bool steady = true;
  for (int i = 0; i < f.eyeCount; ++i) {
    const Vec3 step = previous[i].position - tracked_[i];
    const Vec3 next = f.eyes[i].position - previous[i].position;
    steady = steady && length(step - step_[i]) <= kSteadyStep && length(next - step) <= kSteadyStep;
    tracked_[i] = previous[i].position;
    step_[i] = step;
  }
  if (!drawing) return 0;

  // Halfway through the refreshes this frame can be shown for after its
  // first, at most one ahead.
  const double shown = f.picture == picture_ ? f.displayTime - pictureTimes_[kSteadyPictures] : 0;
  double remaining = pictureInterval() - shown - period;
  if (scene.snow > 0) remaining = std::min(remaining, kSnowAge);
  if (remaining <= 0) return 0;
  float lead = std::min(1.0f, static_cast<float>(0.5 * remaining / period));
  for (int i = 0; i < f.eyeCount; ++i) {
    const EyeMatrices& eye = f.eyes[i];
    const float moved = length(eye.position - previous[i].position);
    const float visible = clearance_[i].parallaxDistance(*room, scene.floor, eye, previous[i]);
    if (visible <= 0) return 0;
    // Half of what compare() allows: the first refresh needs the rest if
    // the runtime revises its prediction.
    lead = std::min({lead, 0.5f * kMaxShift * visible / moved, 0.5f * kMaxTurn / turn(eye, previous[i])});
  }
  return steady ? lead : 0;
}

void FrameReuse::drawn(const Frame& f) {
  if (!enabled_ || !f.scene || f.eyeCount < 1 || f.eyeCount > 2 || !comparable(*f.scene)) {
    last_.reset();
    return;
  }
  Drawn& d = last_ ? *last_ : last_.emplace();
  d.clear = f.scene->clear;
  d.environment = f.scene->environment;
  d.floor = f.scene->floor;
  d.video = f.scene->video;
  d.picture = f.picture;
  d.onPicture = f.onPicture;
  d.alphaBlend = f.alphaBlend;
  d.displayTime = f.displayTime;
  if (f.picture != picture_) {
    picture_ = f.picture;
    std::copy(pictureTimes_ + 1, pictureTimes_ + kSteadyPictures + 1, pictureTimes_);
    pictureTimes_[kSteadyPictures] = f.displayTime;
  }
  const double filmDue = pictureTimes_[kSteadyPictures] + pictureInterval() * kFilmMargin;
  d.until = f.scene->snow > 0 ? f.displayTime + kSnowAge : std::max(f.displayTime + kMaxAge, filmDue);
  d.eyeCount = f.eyeCount;
  for (int i = 0; i < d.eyeCount; ++i) {
    d.eyes[i] = f.eyes[i];
    d.mapOffset[i] = f.mapOffset[i];
  }
  d.targets = f.targets;
  d.maps = f.maps;
  // Kept to compare with: a canvas's Texture may be gone by then, and is
  // not read through these.
  d.overlays = f.scene->overlays;
  d.images.clear();
  for (const OverlayDraw& item : d.overlays) {
    const Texture* texture = nullptr;
    if (const auto* panel = std::get_if<PanelItem>(&item)) texture = panel->texture;
    if (const auto* preview = std::get_if<PreviewItem>(&item)) texture = preview->texture;
    d.images.push_back(texture ? texture->image : VK_NULL_HANDLE);
  }
  std::copy(std::begin(f.scene->controllers), std::end(f.scene->controllers), d.controllers);
  d.light = f.scene->controllerLight;
  std::copy(f.scene->pointer, f.scene->pointer + 4, d.pointer);
}
