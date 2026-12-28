#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The cabin of Space station.
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 shape[2];
  vec4 screen;
  vec4 eye;
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aLightUV;
layout(location = 3) in vec4 aTop;
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aSurface;
layout(location = 0) out vec4 vUV;
layout(location = 1) out vec3 vLit;
layout(location = 2) out vec3 vFilm;
layout(location = 3) out vec3 vAccent;
layout(location = 4) out vec3 vGleam;
layout(location = 5) out vec3 vDaylight;

const vec2 kPicture = vec2(3.9, 2.19375);

// The film as a rounded surface throws it back, blurred with its roughness.
vec3 mirrored(vec3 ray, vec3 normal, float rough) {
  vec3 bounce = reflect(ray, normal);
  float reach = (pc.screen.w - aPosition.z) / min(bounce.z, -0.02);
  if (reach < 0.0 || bounce.z > -0.02) return vec3(0);
  vec2 hit = aPosition.xy + bounce.xy * reach - pc.screen.yz;
  vec2 half_ = kPicture * vec2(0.125, 0.25);
  float spread = rough * reach;
  vec2 k = 1.0 / (half_ * half_ + spread * spread);
  vec4 x = hit.x - kPicture.x * vec4(-0.375, -0.125, 0.125, 0.375);
  vec2 y = hit.y - kPicture.y * vec2(0.25, -0.25);
  vec4 across = exp2(-x * x * k.x) * (half_.x * sqrt(k.x));
  vec2 down = exp2(-y * y * k.y) * (half_.y * sqrt(k.y));
  vec3 upper = pc.zones[0].rgb * across.x + pc.zones[1].rgb * across.y
             + pc.zones[2].rgb * across.z + pc.zones[3].rgb * across.w;
  vec3 lower = pc.zones[4].rgb * across.x + pc.zones[5].rgb * across.y
             + pc.zones[6].rgb * across.z + pc.zones[7].rgb * across.w;
  return (upper * down.x + lower * down.y) / 0.18;
}

// Reflections of the two rows of ceiling lights and the Earth through the bow.
vec3 surroundings(vec3 ray, float rough) {
  float reach = max(3.12 - aPosition.y, 0.0) / max(ray.y, 0.03);
  vec3 above = aPosition + ray * reach;
  float wide = 0.13 + 0.55 * rough * reach;
  float x = (abs(above.x) - 1.66) / wide;
  float z = smoothstep(-wide, wide, 1.8 - abs(above.z - 0.86));
  vec3 lamps = vec3(1.0, 0.93, 0.80) * (0.169 / wide * exp2(-x * x) * z * smoothstep(0.0, 0.12, ray.y));
  float ahead = (-1.7 - aPosition.z) / min(ray.z, -0.03);
  vec2 pane = abs(aPosition.xy + ray.xy * ahead - vec2(0.0, 1.45)) - vec2(2.05, 1.3);
  float open = smoothstep(-0.15 - rough, 0.15 + rough, -max(pane.x, pane.y)) * step(0.0, ahead) * step(ray.z, -0.03);
  float ground = smoothstep(0.30 - rough, 0.42 + rough, -ray.y);
  return lamps + vec3(0.30, 0.46, 0.70) * (open * ground);
}

void main() {
  gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
  vUV = vec4(aUV, (aLightUV.xy * 256.0 + aLightUV.zw) / 257.0);
  vec3 film = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
            + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
            + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
            + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
  float peak = max(film.r, max(film.g, film.b));
  film *= (1.0 + 0.009 / (0.00034 + peak)) / 0.18;

  vec2 folded = aSurface.xy * (255.0 / 127.0) - 1.0;
  vec3 normal = vec3(folded, 1.0 - abs(folded.x) - abs(folded.y));
  if (normal.z < 0.0) normal.xy = (1.0 - abs(normal.yx)) * vec2(normal.x < 0.0 ? -1.0 : 1.0, normal.y < 0.0 ? -1.0 : 1.0);
  normal = normalize(normal);
  vec3 ray = normalize(aPosition - pc.eye.xyz);
  float edge = 1.0 - clamp(-dot(ray, normal), 0.0, 1.0);
  float rough = aSurface.z;
  int code = int(round(aSurface.w * 255.0));
  bool metal = code == 1;
  float nap = code == 2 ? edge * edge * edge : 0.0;
  float body = metal ? 0.25 : 1.0;
  float grazing = edge * edge * (1.0 - rough);
  float gloss = mix(metal ? 0.45 : 0.04, 1.0, edge * grazing * grazing);
  float day = clamp((pc.screen.x - 0.008) / 0.992, 0.0, 1.0);
  vec3 hatch = vec3(0.0130, 0.0066, 0.0022) * smoothstep(0.2, 3.0, aPosition.z);
  vLit = 2.4 * (body * (hatch + day * (1.0 + 0.7 * nap)) + gloss * (0.42 * day));
  vDaylight = day > 0.0 ? surroundings(reflect(ray, normal), rough) * gloss * day : vec3(0);

  float seat = code == 5 ? 1.2 + 2.8 * max(normal.y, 0.0) : code == 6 ? 2.1 : 1.0;
  vFilm = body * film * (0.53 * seat * (1.0 + 0.9 * nap));
  vAccent = (body + 0.05) * vec3(0.0056, 0.0071, 0.0105);
  vGleam = vec3(0);
  if (code == 3) {
    vFilm = vec3(0);
    vAccent = vec3(0);
  } else if (code == 5 || code == 6) {
    vAccent += vec3(0.019, 0.017, 0.015) * max(normal.y, 0.0);
  }
  if (rough < 0.6) vGleam = gloss * mirrored(ray, normal, rough) * 0.9;
}
