#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only
#extension GL_GOOGLE_include_directive : require

#include "treehouse.glsl"

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aFilmUV;  // high bytes, then low bytes
layout(location = 3) in vec4 aTop;     // share of the film's light by zone
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aNight;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec2 vFilmUV;
layout(location = 2) out vec4 vFilm;   // RGB light, outline opacity
layout(location = 3) out vec3 vHit;    // where the mirrored eye ray meets the screen plane, over w
layout(location = 4) out vec3 vGloss;  // strength, metres to the screen, metres a slope moves the reflection
layout(location = 5) out vec3 vRail;
layout(location = 6) out mediump vec4 vDay;    // RGB light, its share of the outline (deck: wetness)
layout(location = 7) out mediump vec4 vBoard;  // signed side and end, wetness contrast, visible gap
layout(location = 8) out mediump float vAcross;

// Light at pause: lamps near, a cool evening over the valley.
vec3 evening(int finish) {
  if (finish == 5) return vec3(0.088, 0.108, 0.134);
  float hut = smoothstep(2.5, 4.5, aPosition.z) * (1.0 - smoothstep(9.5, 11.0, aPosition.z));
  float valley = smoothstep(3.0, 5.0, -aPosition.z) + smoothstep(10.0, 14.0, aPosition.z);
  vec3 near = mix(vec3(0.133, 0.105, 0.081), vec3(0.182, 0.196, 0.172), hut);
  return mix(near, vec3(0.104, 0.114, 0.130), 0.35 * min(valley, 1.0));
}

void main() {
  int finish = int(round(aNight.a * 255.0));
  vec3 place = aPosition, night = aNight.rgb;
  // Most surfaces need just the strength of their lamp. The other two bytes
  // tell how their two pictures compare and which one serves at pause.
  ivec3 code = ivec3(night * 255.0 + 0.5);
  float ratio = 1.0, tint = 1.0;
  bool film = finish == 1 || finish == 35 || finish == 36;
  bool shiny = finish >= 32 && finish <= 38;
  if (finish == 0) ratio = 0.0;
  if (finish == 1) ratio = 1.4;
  if (finish == 4) ratio = 0.5;
  if (shiny) {
    ratio = exp2(float((code.b & 31) - 24) / 4.0);
    tint = film ? 1.25 : 0.8;
    night.b = float(code.b >> 5) / 7.0;
  }
  if (finish == 2 || finish == 16 || finish >= 251 && finish <= 253) {
    ratio = exp2(float(code.g - 128) / 24.0);
    film = !kDeck && code.b > 127;
    tint = kDeck ? 0.8 : exp2(float((code.b & 127) - 64) / 32.0);
    vec3 warm = kDeck && code.r > 250 ? vec3(1.0, 0.82, 0.573) : vec3(1.0, kDeck ? 0.71 : 0.728, kDeck ? 0.37 : 0.469);
    night = code.r > 14 ? night.r * warm : night.r * vec3(1.0, 1.357, 1.786);
  }
  vFilm.a = kEdges && finish == 251 ? 0.5 : 1.0;
  if (kEdges && (finish == 253 || finish == 254)) {
    if (finish == 254) {
      int bits = code.r << 16 | code.g << 8 | code.b;
      vec3 side = vec3(bits >> 18, bits >> 12 & 63, bits >> 6 & 63) / 31.5 - 1.0;
      film = (bits & 32) != 0;
      ratio = exp2(float((bits & 31) - 16) / 4.0);
      place += side * 2.024 * (length(pc.eye.xyz - aPosition) * 0.00076);
      vFilm.a = 0.0;
    }
    night = vec3(14, 19, 25) / 255.0;
  }
  gl_Position = pc.clipFromRoom * vec4(place, 1.0);
  gl_Position.z = (gl_Position.w - 0.25) * 1.000834;
  // How far the lamps are up from the film's level, and the sun after them.
  float raised = kDark ? 0.0 : kLit ? 1.0 : pc.picture.w;
  float sun = kDark ? 0.0 : pc.eye.w;
  vFilmUV = (aFilmUV.xy * 256.0 + aFilmUV.zw) / 257.0;
  if (!kDark) vUV = kLit && film && sun == 0.0 ? vFilmUV : aUV;
  vec3 ray = vec3(aPosition.x - pc.eye.x, pc.eye.y - aPosition.y, aPosition.z - pc.eye.z);
  float profile = floor(aUV.x * 3.0);
  if (kDeck) {
    vHit.z = ray.z;
    // U selects near boards, the deck from bed or distant boards from the deck seat.
    float side = step(0.5, aUV.y);
    if (!kDark) vUV -= vec2(profile / 3.0, side * (32768.0 / 65535.0));
    float end = floor(vFilmUV.y * 4.0) - 2.0;
    vFilmUV.y -= end * (16384.0 / 65535.0);
    // A real gap narrows into the painted one. Looking along the grain
    // exposes the full crack; across the grain the next board hides it.
    float across = abs(dot(ray.xz, vec2(0.315322, 0.948985)));
    float gap = 1.0 - smoothstep(0.88, 2.0, across);
    bool taper = end == -2.0;
    float extent = taper ? 0.88 : step(0.5, profile);
    // The wood curves across its full width even where the gap is real.
    vAcross = 2.0 * side - 1.0;
    vBoard = vec4(vAcross * extent, taper ? 0.0 : end, profile == 0.0 ? 1.0 : 0.8, gap);
  }
  if (kSky) {
    vFilm.rgb = night * night * 0.1;
    return;
  }
  vec3 picture = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
            + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
            + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
            + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
  // Leaves and wood take on more of the film's colour than its average has.
  picture = max(mix(vec3(dot(picture, vec3(0.2126, 0.7152, 0.0722))), picture, 1.25), 0.0) / 0.18;
  vec3 lamp = night * night * (finish == 3 ? 0.8 : 0.1);
  if (shiny) lamp = vec3(0);
  vFilm.rgb = picture + lamp;
  // The film's light on the room and its reflection at each stage.
  float spill = mix(1.0, kSpill, raised) * (1.0 - sun);
  if (!kDark) {
    // Light for the picture this surface shows at pause.
    vec3 match = ratio * vec3(tint, 1.0, 1.0 / tint);
    bool glow = finish == 3 || finish == 0 && aNight.r > 0.8;
    // The boards share one lamp colour here, and less evening light.
    if (kDeck && code.r > 14) lamp = night.r * night.r * vec3(0.1, 0.054, 0.0165);
    vec3 near = kSpill * picture + (finish == 5 || code.r <= 14 ? vec3(0) : 1.7 * lamp);
    vec3 rest = film ? near + evening(finish) * match : evening(finish) + (finish == 5 ? vec3(0) : near * match);
    if (kDeck) rest *= 0.83;
    if (glow) rest = vec3(0.94, 0.49, 0.18);
    // Both pictures mix linearly, so the fades meet the single picture at rest.
    vDay = film ? vec4(vec3(sun), sun) : vec4(mix(rest, vec3(1), sun) * raised, raised);
    if (kLit && film) vDay = vec4(mix(rest, vec3(1), sun), 1);
    vFilm.rgb = vFilm.rgb * (1.0 - raised) + (film ? rest * raised * (1.0 - sun) : vec3(0));
    if (kDeck) vDay.a = aNight.b;
  }
  if (!kEdges) vGloss = vec3(0);
  if (kDeck) {
    vec3 from = vec3(pc.eye.x, 2.0 * aPosition.y - pc.eye.y, pc.eye.z);
    vHit = vec3(from.xy * ray.z + ray.xy * (pc.screen.w - from.z), ray.z);
    const float kRailing = -3.32;
    vec2 at = from.xy * ray.z + ray.xy * (kRailing - from.z);
    vRail = vec3(at * 100.0 + vec2(256, 134) * ray.z, 200.0 * max(aPosition.z - kRailing, 0.0));
    float edge = 1.0 - clamp(ray.y * inversesqrt(max(dot(ray, ray), 1e-4)), 0.0, 1.0);
    float edge2 = edge * edge;
    float reach = max(aPosition.z - pc.screen.w, 0.0);
    bool bed = profile == 1.0;
    float sheen = bed ? 0.45 : profile == 2.0 ? 0.86 : 1.02;
    float slope = bed ? 0.35 : profile == 2.0 ? 0.65 : 1.0;
    vRail.z *= slope;
    vGloss = vec3(mix(1.0, kMirror, raised) * (1.0 - sun) * sheen * (0.04 + 0.96 * edge2 * edge2 * edge), reach * (bed ? 1.65 : 1.0),
                  2.0 * reach * slope);
  } else if (!kEdges && shiny) {
    vec2 xy = aNight.xy * 2.0 - 1.0;
    vec3 peak = vec3(xy, 1.0 - abs(xy.x) - abs(xy.y));
    peak.xy -= clamp(-peak.z, 0.0, 1.0) * mix(vec2(-1), vec2(1), step(vec2(0), xy));
    vec3 eye = normalize(pc.eye.xyz - aPosition);
    float facing = dot(eye, normalize(peak));
    const vec2 surface[] = vec2[](vec2(0.12, 5), vec2(0.46, 14), vec2(0.20, 9),
                                  vec2(0.46, 14), vec2(0.20, 9), vec2(0.038, 3), vec2(0.025, 2));
    vec2 finishLight = surface[finish - 32];
    float width = 1.0 + finishLight.y * max(0.0, 1.0 - facing);
    vGloss = spill * picture * (finishLight.x * night.z / (width * width));
  }
}
