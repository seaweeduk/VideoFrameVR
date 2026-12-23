// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The picture's light in Afterglow: the draw's block, shared by
// afterglow_light.vert and afterglow_light.frag.

#include "common.glsl"

struct AfterglowLightDraw {
  vec4 pose0;  // rows of the screen's pose in local space (as screen.glsl's)
  vec4 pose1;
  vec4 pose2;
  vec4 size;   // width, height, distance, radius of the bend (0 = flat)
  // x: how strong (the picture's light, and the screen's opacity); y: the
  // height of the floor that mirrors it (the room's, or the screen's lower
  // edge if that is lower: a screen too tall for the room stands on it).
  vec4 light;
};
DECLARE_PUSH(AfterglowLightDraw)

// How far the halo reaches past the screen's outline, and the reflection
// past its sides, in the screen's heights; how many times deeper below its
// lower edge's reflection the picture's lies than a mirror's would.
const float kHaloReach = 0.45;
const float kReach = 0.27;
const float kStretch = 2.0;
// A screen on the floor: how far either side of the floor's line (in the
// screen's heights) its reflection comes in over.
const float kFadeIn = 0.05;
// A screen above the floor is mirrored where a mirror would show it, its
// lower edge as deep below the floor as it is above, and satin blurs it
// the more the higher it floats: per meter of that height, how much blur
// the reflection gains (m), how far either side of the lower edge's
// reflection it comes in over (m of depth), and how much further it
// reaches past the sides and the top (m).
const float kGapGloss = 0.35;
const float kGapEdge = 0.8;
const float kGapReach = 0.6;

// How far under the floor (m) the halo has gone out.
const float kHaloUnder = 0.1;

// What a vertex belongs to: the halo around the screen, its reflection or
// its light on the floor.
const int kHaloPart = 0;
const int kReflectionPart = 1;
const int kPoolPart = 2;

// log2 of the glow's texels across its largest level, and its smallest.
const float kGlowLevel = 5.0;
const float kGlowSmallest = 2.0;

// The local point x along the screen's surface and y up it, as screen.vert
// places it.
vec3 surface(float x, float y) {
  vec4 size = pc.draw.size;
  vec3 p = size.w > 0.0 ? vec3(size.w * sin(x / size.w), y, size.w - size.z - size.w * cos(x / size.w))
                        : vec3(x, y, -size.z);
  vec4 q = vec4(p, 1.0);
  return vec3(dot(pc.draw.pose0, q), dot(pc.draw.pose1, q), dot(pc.draw.pose2, q));
}

// The pool, the screen's light on the floor in front of it: a grid of
// kPoolAcross x kPoolOut cells on the floor, from a little behind the
// screen's foot out toward the viewer's side, closer rows near the foot and
// closer columns before the screen's middle. Its light is worked out once a
// frame at the grid's corners, a texel each (afterglow_pool.frag,
// PictureGlow::lightFloor), and the eye passes draw the grid with it
// (afterglow_light.vert). How far it reaches past the screen's sides,
// behind its foot and out from it is in the heights of the screen's middle
// above the floor.
const int kPoolAcross = 28;
const int kPoolOut = 20;
const float kPoolSide = 3.0;
const float kPoolBehind = 0.6;
const float kPoolFar = 6.0;

// What the pool's distances are measured in (m): the screen's middle
// (`centre`, surface(0, 0)) above the floor, or a quarter of the screen's
// height if that is more.
float poolScale(vec3 centre) {
  return max(centre.y - pc.draw.light.y, 0.25 * pc.draw.size.y);
}

// The floor's point at `at` of the grid (0 to 1 across and out), and how
// far it is from the middle of the grid's width (-1 to 1).
vec3 poolPoint(vec2 at, vec3 centre, out float side) {
  float scale = poolScale(centre);
  vec2 across = normalize(vec2(pc.draw.pose0.x, pc.draw.pose2.x));
  vec2 out_ = normalize(vec2(pc.draw.pose0.z, pc.draw.pose2.z));
  side = 2.0 * at.x - 1.0;
  float x = (0.5 * pc.draw.size.x + kPoolSide * scale) * side * (0.35 + 0.65 * side * side);
  float z = scale * ((kPoolFar + kPoolBehind) * at.y * at.y - kPoolBehind);
  return vec3(centre.x + across.x * x + out_.x * z, pc.draw.light.y, centre.z + across.y * x + out_.y * z);
}
