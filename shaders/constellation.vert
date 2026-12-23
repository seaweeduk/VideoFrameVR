#version 450
// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
#include "constellation.glsl"

// Two draws, one per colour. The instance number seeds the same grain in
// both eyes. Everything, including the wake, is a function of elapsed time.
struct Stream {
  vec4 model[3];
  vec4 flight[4];
  vec4 icon;       // arc, height, size, cylinder radius
  vec4 animation;  // seconds, opacity, side (-1 sapphire, +1 jade), axis offset
};
DECLARE_PUSH(Stream)
layout(location = 0) out vec2 uv;
layout(location = 1) flat out vec4 light;  // linear radiance, fraction in soft halo

const float turn = 2.0 * PI;
float t, side, land;
vec3 hue;

vec3 random3(uint i) {
  uvec3 h = uvec3(i, i + 137u, i + 5177u) * uvec3(1597334677u, 3812015801u, 2798796415u);
  h = (h ^ (h >> 16)) * 2246822519u;
  return vec3(h ^ (h >> 13)) * (1.0 / 4294967296.0);
}

vec4 project(vec3 p) {
  vec4 q = vec4(p, 1);
  return eyeClip(currentEye(), vec3(dot(pc.draw.model[0], q), dot(pc.draw.model[1], q),
                                    dot(pc.draw.model[2], q)));
}

// Size in radians. Orient a long spark along its projected path. Keep the
// smallest cores sampled as they recede and extinguish near the viewer.
void spark(vec3 p, vec3 tangent, float radius, vec3 rgb, float halo) {
  EyeData eye = currentEye();
  vec4 q = project(p);
  vec2 span = vec2(eye.tangents.y - eye.tangents.x, eye.tangents.w - eye.tangents.z);
  vec2 extent = vec2(2.0, -2.0) / span;
  vec2 offset = uv * radius;
  if (dot(tangent, tangent) > 0.0) {
    vec4 ahead = project(p + tangent);
    vec2 delta = (ahead.xy * q.w - q.xy * ahead.w) / (extent * max(q.w * q.w, 0.01));
    float len = length(delta);
    vec2 axis = len > 0.00001 ? delta / len : vec2(1, 0);
    offset = axis * (offset.x + uv.x * min(len, 0.12)) + vec2(-axis.y, axis.x) * offset.y;
  }
  gl_Position = q + vec4(offset * extent * q.w, 0, 0);
  light = vec4(rgb * (pc.draw.animation.y * smoothstep(0.16, 0.56, q.w)), halo);
}

// The dark between the currents: a deep shell of stars, suspended dust
// close to the viewer and a few pools of scattered light.
void stars(int i, vec3 a, vec3 b) {
  float az = turn * a.x;
  float y = 2.0 * a.y - 1.0;
  float r = sqrt(max(0.0, 1.0 - y*y));
  vec3 dir = vec3(sin(az) * r, y, cos(az) * r);
  float distance = 0.95 + 28.0 * a.z * a.z;
  vec3 p = dir * distance + vec3(side, 0.4, -0.3) * (0.048 * t);
  float fade = 1.0 - smoothstep(2.78, 3.9, t);
  float hot = pow(b.z, 11.0);
  float pulse = 0.7 + 0.3 * sin(b.y * turn + t * (1.2 + 2.3 * b.x));
  vec3 color = mix(hue, vec3(0.76, 0.91, 1), b.x * b.x);
  if (i < 3) {
    p = 4.0 * vec3(side * (0.17 + a.x * 0.55), (a.y - 0.5) * 0.42 + side * 0.12, -1);
    spark(p, vec3(0), 0.54 + 0.18 * b.x, hue * (0.013 * fade * pulse), 1.0);
  } else {
    float size = 0.0032 + 0.004 * hot + 0.0028 / distance;
    spark(p, vec3(0), size, color * (fade * pulse * (0.082 + 2.1 * hot)), 0.09);
  }
}

// Outline of one half of the play mark. Walk the straight edges and the
// rounded corners separately so even the tip holds together when enlarged.
vec2 bevel(float s) {
  const float normalAngle = 1.012197;
  vec2 start = vec2(-10, 20), tip = vec2(22, 0);
  if (s < 0.26) return vec2(-15, s * (20.0 / 0.26));
  if (s < 0.40) {
    float angle = mix(PI, normalAngle, (s - 0.26) / 0.14);
    return start + 5.0 * vec2(cos(angle), sin(angle));
  }
  if (s < 0.93)
    return mix(start, tip, (s - 0.40) / 0.53) + 5.0 * normalize(vec2(20, 32));
  float angle = normalAngle * (1.0 - s) / 0.07;
  return tip + 5.0 * vec2(cos(angle), sin(angle));
}

vec3 onPanel(vec2 disk) {
  vec4 mark = pc.draw.icon;
  vec2 xy = mark.xy + disk * (mark.z * (72.0 / 256.0));
  float theta = xy.x / mark.w;
  return vec3(mark.w * sin(theta), xy.y, pc.draw.animation.w - mark.w * cos(theta));
}

// After the crossing, the leading sparks sweep around the outside of
// each circle. Their wake fills in behind them as the two arcs close.
vec3 course(float u, float radial, float depth) {
  vec3 a = pc.draw.flight[0].xyz, b = pc.draw.flight[1].xyz;
  vec3 c = pc.draw.flight[2].xyz, d = pc.draw.flight[3].xyz;
  float k = 1.0 - u;
  vec3 path = k*k*k*a + 3.0*k*u*(k*b + u*c) + u*u*u*d;
  if (u < 0.92 && t <= 2.64) return path;

  float angle = turn * (u - 1.0);
  vec2 circle = -side * vec2(cos(angle), sin(angle));
  float fold = max(smoothstep(1.02, 1.42, u) * smoothstep(1.72, 2.9, t), smoothstep(2.38, 2.94, t));
  vec2 disk = vec2(side * (22.0 / 72.0), 0) + circle * mix(1.0, radial, fold);
  float tilt = (1.0 - smoothstep(1.68, 2.96, t)) * sin(angle * 1.3);
  vec3 orbit = vec3(disk * 0.317 + vec2(0, 0.015),
                    d.z + 0.24 * tilt + depth * fold);
  float arc = max(smoothstep(0.92, 1.08, u), smoothstep(2.64, 2.98, t));
  return mix(path, mix(orbit, onPanel(disk), land), arc);
}

// Follow the same landing as the particles. Negative halo selects the
// continuous surface; its light fades as the real Welcome icon comes up.
void mark() {
  uv *= vec2(1.4, 1.1);
  vec3 p = vec3(uv * 0.317 + vec2(0, 0.015), -1.32);
  gl_Position = project(mix(p, onPanel(uv), land));
  float fade = smoothstep(2.64, 3.17, t) * (1.0 - smoothstep(4.03, 4.44, t));
  light = vec4(t, pc.draw.animation.y * fade, land, -1.0);
}

// A wisp arrives from behind, passes the viewer at u=0.375, then
// bends back into the crossing. Sample the same curve for its streak.
vec3 wisp(float u, vec2 pass, vec2 slope, vec3 drift) {
  float v = u - 0.375;
  // Bank around the line of flight and slow as the trail turns in.
  vec2 across = vec2(-pass.y, pass.x);
  vec2 arc = pass + slope * v + across * (0.32 * sin(8.0 * v + side) - 0.24 * side);
  float z = -4.8 * v + 3.6 * max(v, 0.0) * max(v, 0.0);
  vec3 p = vec3(arc, z) + drift;
  float bend = smoothstep(0.51, 0.94, u);
  return mix(p, course(u, 1.0, 0.0) + drift * 0.12, bend);
}

void flyby(int i, vec3 a, vec3 b) {
  // Stagger the closest passes. The high and low wisps enter from
  // across the viewer, while the far sparks take a much wider arc.
  bool ear = i < 128, wide = i >= 352;
  float at = ear ? (side < 0 ? 0.36 : 1.07)
                 : wide ? 0.92 + side * 0.23 : (side < 0 ? 1.32 : 0.64);
  vec2 pass = ear ? vec2(side * 0.35, 0.045 - side * 0.04)
                  : wide ? vec2(side * 1.67, side * 0.78) : vec2(-side * 0.19, side * 0.68);
  vec2 slope = ear ? vec2(-side * 0.38, -side * 0.59)
                   : wide ? vec2(-side * 1.1, -side * 0.9) : vec2(side * 1.58, -side * 0.52);
  float lag = a.x * a.x;
  float speed = (ear ? 0.81 : 0.65) * (0.88 + 0.25 * b.z);
  float u = 0.375 + (t - at - lag * 0.47) * speed;
  if (u <= 0.04 || u >= 1.04) {
    gl_Position = vec4(0, 0, -1, 1);
    light = vec4(0);
    return;
  }
  float width = (ear ? 0.095 : wide ? 0.41 : 0.23) * (0.55 + 1.4 * lag);
  float twist = 10.0 * lag + 3.0 * t + float(i % 3) * 2.1;
  vec3 curl = vec3(cos(twist), sin(twist), 0);
  vec3 drift = (0.48 * curl + (2.0 * b - 1.0) * (0.4 + 0.6 * a.y)) * width;
  float trail = (0.002 + a.y * 0.006) * (1.0 - smoothstep(0.58, 0.94, u));
  vec3 p = wisp(u, pass, slope, drift);
  vec3 tangent = wisp(u + trail, pass, slope, drift) - p;
  float lightUp = smoothstep(0.0, 0.16, t) * smoothstep(0.04, 0.29, u);
  float fade = lightUp * (1.0 - smoothstep(0.79, 1.04, u)) * (1.0 - 0.75 * lag);
  float heat = pow(a.z, 5.0);
  vec3 color = mix(hue, vec3(0.76, 0.94, 1), 0.55 * heat);
  float size = (ear ? 0.013 : wide ? 0.005 : 0.008) * (0.65 + heat);
  spark(p, tangent, size, color * ((0.3 + 1.6 * heat) * fade), 0.22);
}

// A knot of white light and a short diffraction streak at the head of
// each stream. The last glint catches the tip as the two edges meet.
void glint(int i, float u) {
  bool join = i >= 3;
  float level = join ? exp2(-135.0 * (t - 2.96) * (t - 2.96)) * 0.22
                     : smoothstep(0.26, 0.61, t) * (1.0 - smoothstep(2.36, 2.82, t));
  vec3 p = join ? vec3(0.317 * 27.0 / 72.0, 0.015, -1.32) : course(u - 0.025, 1.0, 0.0);
  int l = i % 3;
  float size = l == 0 ? 0.021 : l == 1 ? 0.13 : 0.006;
  vec3 tint = mix(hue, vec3(0.84, 1.0, 1.0), l == 0 ? 0.85 : 0.06);
  float strength = l == 0 ? 3.8 : l == 1 ? 0.24 : 0.65;
  spark(p, vec3(0), size, tint * (strength * level), l == 0 ? 0.45 : 1.0);
  if (l == 2) gl_Position.x += uv.x * gl_Position.w * (join ? 0.56 : 0.34) /
                              (pc.eye.tangents.y - pc.eye.tangents.x);
}

void current(int i, vec3 a, vec3 b) {
  float travel = (t - 0.075 * side + 0.20) / 1.64;
  travel += 0.055 * sin(5.1 * travel + side) * (1.0 - smoothstep(0.55, 1.0, travel));
  float settle = smoothstep(2.44, 3.12, t);
  float lead = mix(travel, 2.0, settle);
  if (i >= 8064 && i < 8070) {
    glint(i - 8064, lead);
    return;
  }
  // Fifteen filaments, each sampled at 128 points. The last 122
  // instances scatter diffuse light along the two brightest threads.
  bool thread = i >= 6144;
  bool fog = i >= 8070;
  int strand = thread ? (i - 6144) / 128 : int(a.y * 15);
  float lag = thread ? (float(i % 128) + 0.5) / 128.0 : a.x;
  if (fog) {
    strand = i < 8131 ? 2 : 4;
    lag = (float((i - 8070) % 61) + 0.5) / 61.0;
  }
  vec3 seed = random3(uint(strand) + (side < 0 ? 41u : 85u));
  float loose = 1.0 - smoothstep(2.14, 2.94, t);
  float u = lead - lag + loose * (seed.x - 0.5) * 0.075;
  if (u <= 0.0) {
    gl_Position = vec4(0, 0, -1, 1);
    light = vec4(0);
    return;
  }
  float phase = turn * (seed.x + u * (1.3 + seed.y) - t * 0.19);
  float width = (0.034 + 0.19 * seed.z) * (0.56 + 0.44 * sin(phase * 0.6 + t));
  width *= 1.0 + 0.65 * (1.0 - smoothstep(0.45, 0.94, u));
  vec3 braid = width * vec3(cos(phase), sin(phase), sin(phase * 1.43));
  float spread = 0.008 + 0.094 * b.x + 0.37 * pow(b.x, 9.0);
  vec3 drift = thread ? vec3(0) : spread * (2.0 * vec3(b.y, a.z, a.y) - 1.0);
  float radial = thread ? 0.96 + 0.04 * seed.y : sqrt(a.z);
  float depth = side * -0.023 + (b.y - 0.5) * 0.085 * (1.0 - radial);
  vec3 centre = course(u, radial, depth);
  vec3 p = centre + loose * (braid + drift);
  float alpha = smoothstep(0.0, 0.24, u) * smoothstep(0.0, 0.4, t);
  float flare = exp2(-68.0 * (t - 2.83) * (t - 2.83));
  float end = 1.0 - smoothstep(3.94, 4.44, t);
  float hot = pow(b.z, 7.0);
  float size = 0.0036 + hot * 0.004;
  vec3 color = mix(hue, vec3(0.71, 0.98, 1), hot * 0.53);
  float power = (0.19 + hot * 2.2) * (1.0 - 0.57 * b.x);
  float tail = (0.00025 + hot * 0.0013) * (1.0 - settle);
  if (thread) {
    size = fog ? 0.080 : 0.0022 + seed.y * 0.002;
    power = fog ? 0.022 : 0.064 + 0.29 * seed.x;
    color = mix(hue, vec3(0.56, 1, 1), 0.18 * seed.z);
    tail = fog ? 0.0 : 0.009;
    alpha *= smoothstep(0.0, 0.085, min(lag, 1.0 - lag)) * (1.0 - smoothstep(3.25, 4.14, t));
  } else if (i >= 420 && i < 900 && radial > 0.76) {
    // A few embers carry their momentum beyond the closing rings.
    float age = max(0.0, t - 2.46 - 0.38 * b.y);
    p += vec3(-side * cos(turn*u), -side * sin(turn*u), 1.4 * a.y - 0.6)
         * (0.16 + 0.47 * b.x) * age;
    spark(p, vec3(0), size, color * power * alpha * (1.0 - smoothstep(0.18, 0.9, age)), 0.18);
    return;
  }
  // Sculpt the overlap in the settled cloud. Leave a dark play-shaped
  // opening and catch its bevel with a little of the crossing light.
  vec2 xy = side * (vec2(22, 0) - radial * 72.0 * vec2(cos(turn*u), sin(turn*u)));
  float edge = play(xy);
  float lock = smoothstep(2.38, 2.92, t);
  float overlap = 1.0 - smoothstep(69.0, 73.0, length(xy + vec2(22.0 * side, 0)));
  color = mix(color, vec3(0.42, 1.0, 0.87), lock * overlap);
  power *= 1.0 + lock * (1.8 * exp2(-abs(edge)) + 0.85 * flare);
  power *= mix(1.0, 0.12, land);
  if (!thread) power *= 1.0 - 0.85 * smoothstep(2.78, 3.31, t);
  alpha *= mix(1.0, smoothstep(-0.6, 1.2, edge), lock);
  if (i < 420) {
    vec2 outline = bevel(a.x) * vec2(1, side) / 72.0;
    vec3 rim = vec3(outline * 0.317 + vec2(0, 0.015), -1.32);
    float trace = smoothstep(2.4, 2.76, t - 0.21 * a.x);
    p = mix(p, mix(rim, onPanel(outline), land), trace);
    color = mix(color, vec3(0.59, 1.0, 0.94), trace);
    alpha = mix(alpha, 0.64, trace);
  }
  vec3 tangent = course(u + tail, radial, depth) - centre;
  spark(p, tangent, size, color * (power * alpha * end), fog ? 1.0 : thread ? 0.46 : 0.12);
}

void main() {
  uv = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 2.0 - 1.0;
  t = pc.draw.animation.x;
  side = pc.draw.animation.z;
  hue = side < 0 ? vec3(0.024, 0.25, 1.0) : vec3(0.012, 1.0, 0.53);
  land = smoothstep(3.42, 4.17, t);
  int i = gl_InstanceIndex;
  if (i == 10752) {
    mark();
    return;
  }
  uint id = uint(i) + (side < 0 ? 13717u : 1717u);
  vec3 a = random3(id), b = random3(id + 71339u);
  if (i < 2048) stars(i, a, b);
  else if (i < 10240) current(i - 2048, a, b);
  else flyby(i - 10240, a, b);
}
