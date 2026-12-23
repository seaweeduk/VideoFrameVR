#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 patchShape[2];  // centre (m) and variance (m²) on the screen plane
  vec4 screen;  // house dimmer, centre of mount
  vec4 eye;
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aWeights;
layout(location = 3) in vec4 aTop;
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aTint;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vLight;

// Visibility, distance, surface orientation and bounce are baked once
// for each patch of the mount. Only its colour changes during playback.
vec3 incident() {
  return pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
       + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
       + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
       + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
}

// Convolving two Gaussians just adds their variances. A rougher surface
// makes a small reflection wider and dimmer, without enlarging a broad
// source by the same factor.
float patchLight(vec2 point, vec4 source, vec2 blur) {
  vec2 inv = inversesqrt(source.zw + blur);
  vec2 d = (point - source.xy) * inv;
  return inv.x * inv.y * exp2(-0.72135 * dot(d, d));
}

// Mirror the eye ray in a horizontal or vertical surface, then intersect
// the flat mount. The two patches approximate the blurred reflected film.
vec3 reflection() {
  vec3 ray = aPosition - pc.eye.xyz;
  uint code = uint(round(aTint.a * 255.0));
  bool side = code >= 128u;
  uint finish = (code >> 5) & 3u;
  float gain = float(code & 31u) / 31.0;
  vec2 slope = side ? vec2(-1, 1) : vec2(1, -1);
  vec2 point = aPosition.xy + slope * ray.xy *
               ((aPosition.z - pc.screen.w) / max(-ray.z, 0.01));
  // Along and across the grain, in square metres. Lacquer keeps small
  // lights distinct. Brushed trim pulls them into long ribbons.
  vec2 blur = finish == 0u ? vec2(0.70, 0.30) :  // satin
              finish == 1u ? vec2(0.14, 0.21) :  // lacquer
              finish == 2u ? vec2(1.35, 0.09) :  // brushed
                             vec2(1.55, 0.85);   // fabric
  if (side) blur = blur.yx;
  // The nap mostly catches light when looking along the surface.
  float n = side ? ray.x : ray.y;
  float grazing = 1.0 - n * n / max(dot(ray, ray), 0.0001);
  gain *= gain * (finish == 3u ? grazing * grazing : 1.0);
  vec3 left = vec3(pc.zones[0].w, pc.zones[1].w, pc.zones[2].w);
  vec3 right = vec3(pc.zones[4].w, pc.zones[5].w, pc.zones[6].w);
  return gain * (left * patchLight(point, pc.patchShape[0], blur)
               + right * patchLight(point, pc.patchShape[1], blur));
}

// A rolled edge contains a range of slopes. Use the horizontal component
// of the halfway vector to move its sheen across the roll, per eye. The
// leather lobe is wider and much weaker than the one on brushed metal.
float sheen(vec2 normal, vec3 toScreen, bool metal) {
  vec3 toEye = pc.eye.xyz - aPosition;
  vec2 h = toEye.xz * inversesqrt(max(dot(toEye, toEye), 0.0001))
         + toScreen.xz * inversesqrt(max(dot(toScreen, toScreen), 0.0001));
  float shine = max(dot(h, normal), 0.0) * inversesqrt(max(dot(h, h), 0.04));
  shine *= shine;
  shine *= shine;
  if (!metal) return shine;
  shine *= shine;
  return shine * shine;
}

void main() {
  gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
  vUV = aUV;
  vec3 light = incident() * (2.0 * aWeights.z);
  vec3 spill = light * aTint.rgb;
  float house = dot(aWeights.xy, vec2(pc.zones[3].w, pc.zones[7].w));
  if (aWeights.w == 1.0) {
    spill += reflection();
  } else if (aWeights.w > 0.0) {
    vec3 toScreen = pc.screen.yzw - aPosition;
    float code = round(aWeights.w * 255.0);
    bool metal = code >= 128.0;
    float angle = (code - (metal ? 128.0 : 1.0)) * (6.2831853 / 126.0);
    vec2 normal = vec2(cos(angle), sin(angle));
    float highlight = sheen(normal, toScreen, metal) * aTint.a;
    // The clear coat on leather reflects the colour of the light. On
    // bare metal the reflection takes on the tint of the metal instead.
    spill += highlight * (metal ? 16.0 * spill : 3.5 * light);
    // The warm ceiling cove is still visible when the movie goes black.
    float cove = sheen(normal, vec3(0.0, 1.0, -0.3), metal);
    house *= 1.0 + cove * aTint.a * (metal ? 3.0 : 0.42);
  }
  vLight = vec4(spill * (1.0 - pc.screen.x), house);
}
