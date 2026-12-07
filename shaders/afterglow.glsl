// Afterglow's sky and floor: the draw's block, shared by afterglow.vert and
// afterglow.frag.

#include "common.glsl"

struct AfterglowDraw {
  vec4 zenith;  // rgb: the sky overhead, linear; w: the eye's height above the floor
  vec4 left;    // rgb: the core's colour left of the light's bearing; w: x of the bearing
  vec4 across;  // rgb: its colour right of the bearing, less the left's; w: z of the bearing
  vec4 dome;    // rgb: the dome's colour
  vec4 pool;    // rgb: the floor's lift around the person; w: 1 with any
  vec4 person;  // xy: the eye's x and z from where the person stands
  // How fast the core and the dome fall off around the horizon, and 1 /
  // how high the dome and the core's long tail reach (sines of elevation).
  vec4 shape;
  // How much of the core is its long tail, its line and its glow; w: how
  // much of the sky the floor mirrors at grazing.
  vec4 profile;
  vec4 heights;  // 1 / how high the line and the glow reach
};

DECLARE_PUSH(AfterglowDraw)

// The dome and the core fall off around the horizon from the light's
// bearing as 2^(k (c - 1)), c being the cosine of the angle from it
// (shape.xy: the look's own dome is 0.35 of itself to the sides and 0.13
// behind, its core half of itself 25 degrees either way and gone by the
// sides). c goes to 0 overhead, from every side alike.
// How high they reach: the dome (shape.z) rises a little to its brightest
// at 0.6 of its height and fades slowly above. The core is three parts
// (profile.xyz): a long tail (shape.w) that falls off as the dome does,
// 1 / (1 + y²), so that it still warms the dome ten degrees up and the two
// read as one glow; and a line and a glow over it (heights.xy), 1 / (1 +
// y²)², which are gone a few of their heights up and leave the sky black.
// All are lower away from the bearing, down to kThin of their height.
const float kDomeRise = 3.0;
const float kThin = 0.35;
// How far to either side of the bearing (the sine of the angle) the core's
// colour has become that side's.
const float kSides = 0.8;
// The floor: a dielectric's reflectance straight down, the Fresnel rise
// toward grazing (1 / its half-reflecting sine²), where it mirrors
// profile.w of the sky, and how much taller the satin makes the light it
// reflects.
const float kF0 = 0.04;
const float kFresnel = 29.0;
const float kSatin = 1.3;

// The line and the glow reach no further from the horizon than this (sines
// of elevation: in the sky, and in the floor), fading out over the last
// kReachFade of it, so that with a picture open the rest of the view is
// black and is not drawn (afterglow.cpp's kHorizonUp and kHorizonDown).
const float kReachUp = 0.42;
const float kReachDown = 0.3;
const float kReachFade = 0.4;

// x: the core at the direction d, by how near the light's bearing it is; y:
// how far its colour there is the right's.
vec2 coreAround(AfterglowDraw a, vec3 d) {
  vec2 toLight = vec2(a.left.w, a.across.w);
  float side = d.z * toLight.x - d.x * toLight.y;
  float s = clamp(0.5 + side / (2.0 * kSides), 0.0, 1.0);
  return vec2(exp2(a.shape.x * (dot(d.xz, toLight) - 1.0)), s * s * (3.0 - 2.0 * s));
}

// The core's line and glow, t above or below the horizon (a sine; `thin`:
// the same in the core's height there); `floor_`: 1 in the floor.
float lineAndGlow(AfterglowDraw a, float thin, float t, float floor_) {
  float line = thin * a.heights.x, glow = thin * a.heights.y;
  line = 1.0 / (1.0 + line * line);
  glow = 1.0 / (1.0 + glow * glow);
  float reach = mix(kReachUp, kReachDown, floor_);
  float w = clamp((reach - t) / (kReachFade * reach), 0.0, 1.0);
  return (a.profile.y * line * line + a.profile.z * glow * glow) * w * w * (3.0 - 2.0 * w);
}

// How much of the sky the floor mirrors, t below the horizon.
float mirrored(AfterglowDraw a, float t) {
  float g = 1.0 / (1.0 + kFresnel * t * t);
  return kF0 + (a.profile.w - kF0) * g * g;
}

// The light from the direction d (a unit vector); floor_: 1 in the floor, 0
// in the sky (between the two only across the horizon's own line).
vec3 light(AfterglowDraw a, vec3 d, float floor_) {
  // How near the light's bearing the view is.
  float dome = exp2(a.shape.y * (dot(d.xz, vec2(a.left.w, a.across.w)) - 1.0));
  vec2 core = coreAround(a, d);

  // The floor shows the sky's light reflected, a little taller.
  float t = abs(d.y);
  float e = t / mix(1.0, kSatin, floor_);
  float x = e * a.shape.z / mix(kThin, 1.0, dome);
  x *= x;
  float thin = e / mix(kThin, 1.0, core.x);
  float y = thin * a.shape.w;
  dome *= (1.0 + kDomeRise * x) / ((1.0 + x) * (1.0 + x));
  core.x *= a.profile.x / (1.0 + y * y) + lineAndGlow(a, thin, t, floor_);
  vec3 rgb = a.zenith.rgb + core.x * (a.left.rgb + core.y * a.across.rgb) + dome * a.dome.rgb;
  return rgb * mix(1.0, mirrored(a, t), floor_);
}

// The same with a picture open and the room's own light gone: no sky, no
// dome and no long tail, only the line and the glow.
vec3 horizonLight(AfterglowDraw a, vec3 d, float floor_) {
  vec2 core = coreAround(a, d);
  float t = abs(d.y);
  float thin = t / (mix(1.0, kSatin, floor_) * mix(kThin, 1.0, core.x));
  vec3 rgb = core.x * lineAndGlow(a, thin, t, floor_) * (a.left.rgb + core.y * a.across.rgb);
  return rgb * mix(1.0, mirrored(a, t), floor_);
}

// Half a step of the 8-bit image either way at the pixel (interleaved
// gradient noise): no smooth gradient bands, however dark.
vec3 dithered(vec3 rgb, vec2 pixel) {
  float n = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
  vec3 grain = max(vec3(0.000303), 0.00714 * sqrt(rgb));
  return max(rgb + (n - 0.5) * grain, 0.0);
}

