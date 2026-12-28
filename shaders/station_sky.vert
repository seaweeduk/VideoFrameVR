#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The window, the display, Earth and stars.
layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 zones[8];
  vec4 shape[2];
  vec4 screen;
  vec4 eye;
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aKind;
layout(location = 3) in vec4 aTop;
layout(location = 4) in vec4 aBottom;
layout(location = 5) in vec4 aTint;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vLight;
layout(location = 2) out vec3 vMoon;

void main() {
  vUV = aUV;
  vMoon = vec3(0);
  float day = clamp((pc.screen.x - 0.008) / 0.992, 0.0, 1.0);
  if (aTint.w < 0.98) {
    gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
    vec3 film = pc.zones[0].rgb * aTop.x + pc.zones[1].rgb * aTop.y
              + pc.zones[2].rgb * aTop.z + pc.zones[3].rgb * aTop.w
              + pc.zones[4].rgb * aBottom.x + pc.zones[5].rgb * aBottom.y
              + pc.zones[6].rgb * aBottom.z + pc.zones[7].rgb * aBottom.w;
    float peak = max(film.r, max(film.g, film.b));
    float dim = 0.00032 / (0.00032 + peak);
    vLight = vec4((film * (1.0 + dim * aKind.w * 255.0) / 0.18 + aKind.rgb * 0.031) * aTint.rgb, day);
    return;
  }
  gl_Position = pc.clipFromRoom * vec4(aPosition + pc.eye.xyz, 1.0);
  // At night the moon lights the clouds and the land. Everything outside
  // rises with a bright film, or the eye would lose it beside the picture.
  vec3 film = pc.zones[0].rgb + pc.zones[1].rgb + pc.zones[2].rgb + pc.zones[3].rgb
            + pc.zones[4].rgb + pc.zones[5].rgb + pc.zones[6].rgb + pc.zones[7].rgb;
  float bright = dot(film, vec3(0.7, 1.4, 0.2));
  float night = (1.0 - day) * (1.0 - aKind.x);
  float level = night * mix(1.0, 3.4, bright / (bright + 0.55));
  vMoon = vec3(0.0125, 0.0185, 0.0290) * level;
  vLight = vec4(aTint.rgb * (0.030 * level), mix(day, 0.048, aKind.x));
}
