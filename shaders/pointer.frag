#version 450
#extension GL_GOOGLE_include_directive : require

#include "pointer.glsl"

layout(location = 0) in vec2 vLocal;
layout(location = 0) out vec4 fragColor;

void main() {
  vec4 c = pc.draw.color;
  if ((pc.draw.mode.x & kPointerRing) != 0u) {
    // A ring and centre pip. Lift the pointer colour in dark rooms and
    // keep a dark outline on both edges for light upholstery.
    float r = length(vLocal);
    float w = max(0.001, 0.6 * fwidth(r));
    float d = min(abs(r - 0.80) - 0.075, r - 0.135);
    vec4 ink = mix(c, vec4(c.a), 0.20);
    vec4 edge = vec4(0.009, 0.012, 0.017, 1.0) * (0.90 * c.a);
    c = mix(ink, edge, smoothstep(-w, w, d));
    c *= 1.0 - smoothstep(0.065 - w, 0.065 + w, d);
  }
  if ((pc.draw.mode.x & kPointerDot) != 0u) {
    // A dark rim, the outer 35% of the radius, keeps the dot clear on light panels.
    const float kRimFrom = 0.65;
    const vec3 kRimColor = vec3(0.025, 0.030, 0.037);  // charcoal, linear
    const float kRimAlpha = 0.93;
    float r = length(vLocal);
    float w = fwidth(r);
    vec4 rim = vec4(kRimColor, 1.0) * (kRimAlpha * c.a);
    c = mix(c, rim, smoothstep(kRimFrom - w, kRimFrom, r));
    c *= 1.0 - smoothstep(1.0 - w, 1.0, r);
  }
  if ((pc.draw.mode.x & kPointerBeam) != 0u) {
    // The first two corners are at the controller, the last two at the dot.
    float remaining = clamp(0.5 * (1.0 - vLocal.y), 0.0, 1.0);
    c *= pow(remaining, 1.5);
  }
  fragColor = c;
}
