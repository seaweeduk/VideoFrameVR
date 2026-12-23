#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require

// The picture's light in Afterglow, added over the sky
// (afterglow_light.vert): in the halo, the picture's nearest part, falling
// off from the screen's outline and softer the farther out; on the floor,
// the light afterglow_pool.frag worked out at the corners around; in the
// reflection, the picture mirrored and drawn out toward the viewer, the
// blurrier the deeper below the floor and the higher the screen floats
// over it, as much as a satin floor keeps of its gloss at the view's
// slope. Smooth everywhere: every edge fades.

#include "afterglow_light.glsl"

// PictureGlow's, trilinear, clamped: the glow, or for the pool its light, a
// texel for each corner of its grid.
layout(set = 0, binding = 0) uniform sampler2D glow;
layout(location = 0) in vec2 vPlace;
layout(location = 1) in vec4 vView;
layout(location = 2) flat in int vKind;
layout(location = 0) out vec4 fragColor;

// The halo: its strength at the outline, how far out it is half that but
// for its reach (it is brightest close in, with a long faint tail, as a
// lamp behind the screen would light a wall), its blur at the outline and
// how much more per height out (in the screen's heights), and from what
// height (m) above the floor it fades out toward it, gone a little below,
// where the floor's reflection takes over.
const float kHalo = 0.10;
const float kHaloNear = 0.07;
const float kHaloBlur = 0.03;
const float kHaloSoften = 0.5;
const float kHaloFloor = 0.7;
// The reflection: its strength, the rise of the floor's gloss toward a
// mirror at grazing (1 / its half-reflecting sine², sharper than the sky's
// Fresnel in afterglow.frag, as satin keeps a clear reflection only low),
// its blur across where it leaves the floor and per height deeper (in the
// screen's heights) and how far apart its taps are along it (in blurs).
const float kReflection = 75.0;
const float kFresnel = 60.0;
const float kGlossFrom = 0.04;
const float kGloss = 0.08;
const float kAlong = 1.0;

// 1 within `reach` of the middle, 0 beyond it by `soft`, smoothly between.
float inside(float x, float reach, float soft) {
  float s = clamp((reach - x) / (2.0 * soft) + 0.5, 0.0, 1.0);
  return s * s * (3.0 - 2.0 * s);
}

void main() {
  vec2 size = pc.draw.size.xy;
  vec2 uv = vec2(0.5 + vPlace.x / size.x, 0.5 - vPlace.y / size.y);  // mpv stores frames top row first
  vec3 rgb;
  if (vKind == kPoolPart) {
    rgb = textureLod(glow, (vPlace * vec2(kPoolAcross, kPoolOut) + 0.5) / vec2(kPoolAcross + 1, kPoolOut + 1), 0.0).rgb;
  } else if (vKind == kHaloPart) {
    float away = length(max(abs(vPlace) - 0.5 * size, 0.0)) / size.y;
    float q = max(1.0 - away / kHaloReach, 0.0);
    float lod = kGlowLevel + log2(kHaloBlur + kHaloSoften * away);
    float fall = kHalo * q * q * kHaloNear / (kHaloNear + away) * smoothstep(-kHaloUnder, kHaloFloor, vView.w);
    rgb = fall * textureLod(glow, clamp(uv, 0.0, 1.0), lod).rgb;
  } else {
    // The picture's own depth below its lower edge's reflection, and the
    // blur its height above the floor adds (both in the screen's heights).
    float gap = vView.z;
    float lifted = kGapGloss * gap / size.y;
    float blur = kGlossFrom + kGloss * max(vView.w - gap, 0.0) / size.y + lifted;
    float lod = kGlowLevel + log2(blur);
    vec2 along = vec2(0.0, kAlong * blur);
    vec3 c = 0.5 * textureLod(glow, uv, lod).rgb +
             0.25 * (textureLod(glow, uv - along, lod).rgb + textureLod(glow, uv + along, lod).rgb);
    float t = -vView.y * inversesqrt(dot(vView.xy, vView.xy));
    float g = 1.0 / (1.0 + kFresnel * t * t);
    // Its edges: the sides and the top as soft as the blur, within what
    // is drawn of them; the lower edge's coming in. A reflection blurred
    // wider than the picture is dimmer by as much.
    float reach = kReach * size.y + kGapReach * gap;
    float edge = max(kFadeIn * size.y, kGapEdge * gap);
    float seen = inside(abs(vPlace.x), 0.5 * size.x, min(2.0 * blur * size.y, reach)) *
                 inside(vPlace.y, 0.5 * size.y, min((0.5 * kReach + 2.0 * lifted) * size.y, 0.5 * reach)) *
                 smoothstep(-edge, edge, vView.w - gap) / (1.0 + 4.0 * lifted * lifted);
    rgb = (kReflection * g * g * seen) * c;
  }
  // Dithered as the sky is (afterglow.glsl), with the noise moved aside so
  // that the two do not add up in step.
  rgb *= pc.draw.light.x;
  float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(37.0, 17.0), vec2(0.06711056, 0.00583715))));
  fragColor = vec4(rgb + (n - 0.5) * 0.00714 * sqrt(rgb), 0.0);
}
