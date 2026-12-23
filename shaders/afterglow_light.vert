#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// The picture's light in Afterglow (SceneRenderer::drawAfterglowLight), as
// the screen's own surface, flat or bent as screen.vert bends it, so it
// follows the screen wherever it is and has its depth in each eye:
//  - the halo: the surface around the screen, out to kHaloReach of its height
//    past its outline, a little under the screen's edges so that no gap
//    opens between them, and not under the rest of it;
//  - the reflection: the surface from where it meets the floor to past the
//    picture's top, mirrored in the floor: as deep as a mirror shows it up
//    to the picture's lower edge, and from there stretched kStretch times as
//    deep, as a satin floor draws a light out toward the viewer; and above
//    it, where the screen stands on the floor, a bridge: the surface itself
//    a little up from the floor, over which the reflection comes in. None
//    with the eye below the floor.
//  - the pool: the floor in front of the screen, as the screen lights it,
//    the way a lamp's light lies on a floor: nothing at its foot, most a
//    little out from it, further out and fainter the higher the screen is.
//    It is what a screen held over the floor is seen to stand over. Its
//    light is a texel for each corner of its grid (afterglow_pool.frag).
// Triangles, two to a cell: kColumns x 3 of the halo (the middle one of
// each row's kAcross being the screen's), then kColumns x 3 of the
// reflection (the bridge, the surface under the picture, the picture),
// then kPoolAcross x kPoolOut of the pool.

#include "afterglow_light.glsl"

// On the surface, from its middle (m); the pool's: where in its grid, 0 to 1.
layout(location = 0) out vec2 vPlace;
// xy: the reflection from the eye, how far toward the screen's middle
// level and how far up (so that the floor's gloss is the same across the
// screen's width, without brighter corners); z: how high the picture's
// lower edge is above the floor (m); w: the halo's height above the floor,
// or the reflection's depth below it (m; the bridge's is negative).
layout(location = 1) out vec4 vView;
layout(location = 2) flat out int vKind;

const int kSide = 2;     // cells across each side's reach
const int kAcross = 32;  // cells across the screen
const int kColumns = kAcross + 2 * kSide;
const int kHaloCells = 3 * kColumns;  // src/afterglow.h counts these and the reflection's
const float kOverlap = 0.005;  // in the screen's heights
const int kReflectionCells = 3 * kColumns;
const ivec2 kCorner[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

// The column edge i's place across the surface: the sides' cells over the
// reach past `inner`, the screen's between.
float column(int i, float inner, float reach) {
  if (i < kSide) return -inner - reach * float(kSide - i) / float(kSide);
  if (i > kSide + kAcross) return inner + reach * float(i - kSide - kAcross) / float(kSide);
  return inner * (2.0 * float(i - kSide) / float(kAcross) - 1.0);
}

void main() {
  int cell = gl_VertexIndex / 6;
  ivec2 corner = kCorner[gl_VertexIndex % 6];
  float w = pc.draw.size.x, h = pc.draw.size.y, floorY = pc.draw.light.y;
  float reach = kReach * h, halo = kHaloReach * h, overlap = kOverlap * h;
  EyeData e = currentEye();
  gl_Position = vec4(0.0, 0.0, 0.0, 1.0);  // nothing, unless placed
  vPlace = vec2(0.0);
  vView = vec4(0.0);
  if (cell < kHaloCells) {
    vKind = kHaloPart;
    int i = cell % kColumns + corner.x, row = cell / kColumns;
    if (row == 1 && cell % kColumns >= kSide && cell % kColumns < kSide + kAcross) return;
    int j = row + corner.y;
    float inner = 0.5 * h - overlap;
    float x = column(i, 0.5 * w - overlap, halo + overlap);
    // No lower than where the halo has gone out under the floor
    // (afterglow_light.frag): nothing of it shows there.
    float up = pc.draw.pose1.y;
    float low = -0.5 * h - halo;
    if (up > 0.05) low = max(low, (floorY - kHaloUnder - surface(x, 0.0).y) / up);
    float y = j == 0 ? min(low, -inner) : j == 3 ? 0.5 * h + halo : j == 1 ? max(low, -inner) : max(low, inner);
    vPlace = vec2(x, y);
    vec3 p = surface(x, y);
    vView.w = p.y - floorY;
    gl_Position = eyeClip(e, p);
    return;
  }
  cell -= kHaloCells;
  // No reflection and no pool, decided alike for every vertex, with the
  // screen lying down or the eye below the floor.
  float up = pc.draw.pose1.y;
  if (up < 0.1 || e.position.y <= floorY) return;
  vec3 centre = surface(0.0, 0.0);
  if (cell >= kReflectionCells) {
    vKind = kPoolPart;
    cell -= kReflectionCells;
    vPlace = vec2(cell % kPoolAcross + corner.x, cell / kPoolAcross + corner.y) / vec2(kPoolAcross, kPoolOut);
    float side;
    gl_Position = eyeClip(e, poolPoint(vPlace, centre, side));
    return;
  }
  vKind = kReflectionPart;
  int band = cell / kColumns;  // the bridge, under the picture, the picture
  // How high the picture's lower edge is above the floor below the screen's
  // middle: what the reflection's reach and edges follow.
  float lift = max(centre.y - 0.5 * h * up - floorY, 0.0);
  float side = reach + kGapReach * lift;
  vPlace.x = column(cell % kColumns + corner.x, 0.5 * w, side);
  // ... and below this column (up it is pose1.y). A column of a tilted or
  // rolled screen whose own lower edge is below the floor meets it above
  // that.
  float meets = (floorY - surface(vPlace.x, 0.0).y) / up;
  float under = max(meets, -0.5 * h);
  float gap = (under - meets) * up;
  // The bridge: the surface itself, from the floor up as far as the
  // reflection's coming in reaches above it.
  float bridge = max(max(kFadeIn * h, kGapEdge * gap) - gap, 0.0) / up;
  vPlace.y = band == 0 ? meets + (corner.y == 0 ? bridge : 0.0)
           : band == 1 ? (corner.y == 0 ? meets : under)
                       : (corner.y == 0 ? under : 0.5 * h + side);
  vec3 floorPoint = surface(vPlace.x, meets);
  vec3 p = surface(vPlace.x, vPlace.y);
  float above = p.y - floorY;
  float depth = band == 2 ? gap + kStretch * (above - gap) : above;
  if (band != 0) p.y = floorY - depth;
  vView.z = gap;
  vView.w = band == 0 ? -above : depth;
  vec3 from = (band == 0 ? floorPoint : p) - e.position.xyz;
  vec2 ahead = centre.xz - e.position.xz;
  vView.xy = vec2(dot(from.xz, ahead) * inversesqrt(max(dot(ahead, ahead), 1e-6)), from.y);
  gl_Position = eyeClip(e, p);
}
