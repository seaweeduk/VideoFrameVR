#version 450

layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
  vec4 left;
  vec4 right;
  vec4 zones[8];
  vec4 eye;
  vec4 screen;  // reciprocal width and height, elevation, distance
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aWeights;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vLight;

// Close to the screen each surface mainly sees the part nearest it.
// Farther back use the two broad, artist-weighted halves instead.
vec3 incident(vec3 toScreen) {
  vec3 broad = pc.left.rgb * aWeights.y + pc.right.rgb * aWeights.z;
  float nearScreen = 1.0 - smoothstep(0.3, 3.6, abs(toScreen.z));
  if (nearScreen <= 0.0) return broad;
  vec2 uv = toScreen.xy * pc.screen.xy;
  vec3 t = smoothstep(vec3(0), vec3(1), vec3(1.5 - 4.0 * uv.x) - vec3(0, 1, 2));
  vec3 top = mix(mix(pc.zones[0].rgb, pc.zones[1].rgb, t.x),
                 mix(pc.zones[2].rgb, pc.zones[3].rgb, t.z), t.y);
  vec3 bottom = mix(mix(pc.zones[4].rgb, pc.zones[5].rgb, t.x),
                    mix(pc.zones[6].rgb, pc.zones[7].rgb, t.z), t.y);
  vec3 local = mix(top, bottom, smoothstep(-0.4, 0.4, uv.y));
  return mix(broad, local * (aWeights.y + aWeights.z), 0.84 * nearScreen);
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
  // Red selects the dimmable part of the bake. Bring up the other two
  // channels' screen reflections as the house lights dim.
  vec3 toScreen = vec3(0.0, pc.screen.z, -pc.screen.w) - aPosition;
  vec3 spill = incident(toScreen);
  float house = mix(1.0, pc.left.w, aWeights.x);
  if (aWeights.w > 0.0) {
    float code = round(aWeights.w * 255.0);
    bool metal = code >= 128.0;
    float angle = (code - (metal ? 128.0 : 1.0)) * (6.2831853 / 126.0);
    vec2 normal = vec2(cos(angle), sin(angle));
    float highlight = sheen(normal, toScreen, metal);
    spill *= 1.0 + highlight * (metal ? 8.0 : 1.45);
    // The warm ceiling cove is still visible when the movie goes black.
    float cove = sheen(normal, vec3(0.0, 1.0, -0.3), metal);
    house *= 1.0 + cove * (metal ? 2.0 : 0.28);
  }
  vLight = vec4(spill * (1.0 - pc.left.w), house);
}
