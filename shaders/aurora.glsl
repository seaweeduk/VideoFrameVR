// SteamVR's environment light: four colours spread around the horizon by
// direction, the room's light, which its sky, horizon and floor are lit by
// (shaders/aurora.frag). Include common.glsl first.
//
// The colours come as the square roots of linear light: what mixes them here
// is squared afterwards, as SteamVR's shaders do (src/aurora.cpp).

struct AuroraDraw {
  vec4 colours[4];  // rgb: the colours toward -Z, +X, -X and +Z (after the turn)
  vec4 turn;        // xy: cos and sin of the colours' turn about up; zw: height scales above and below
  vec4 shafts;      // x: the shafts' phase; y: the noise's level (< 0: no shafts); z: its gain;
                    // w: the far floor's brightness (before squaring; 0: black)
  vec4 tiles;        // x: the tiles' own colour (grey); y: how much of the colours they reflect
};

// How much of each colour lights direction d (unit, local space), before the
// fade above and below the horizon.
vec4 auroraWeights(vec3 d, vec4 turn) {
  float x = turn.x * d.x - turn.y * d.z;
  float z = turn.y * d.x + turn.x * d.z;
  return vec4(-z, x, -x, z);
}

// The light toward direction d (unit): what the sky is lit by there.
vec3 auroraColour(AuroraDraw a, vec3 d) {
  vec4 w = clamp(auroraWeights(d, a.turn), 0.0, 1.0);
  w *= w;
  float scale = d.y >= 0.0 ? a.turn.z : a.turn.w;
  float v = clamp(1.0 - abs(d.y) * scale, 0.0, 1.0);
  return (w.x * a.colours[0].rgb + w.y * a.colours[1].rgb + w.z * a.colours[2].rgb +
          w.w * a.colours[3].rgb) * (v * v);
}

// The light a shiny surface reflects along r (unit): broader than the sky's,
// which is half of it, and fading upward as slowly as the sky does below.
vec3 auroraReflected(AuroraDraw a, vec3 r) {
  vec4 v = auroraWeights(r, a.turn);
  vec4 w = clamp(v, 0.0, 1.0);
  w = mix(w * w, 0.25 * v + 0.25, 0.5);
  float h = clamp(1.0 - abs(r.y) * a.turn.w, 0.0, 1.0);
  float vertical = mix(h * h, 0.22676, 0.5);
  vec3 c = vertical * (w.x * a.colours[0].rgb + w.y * a.colours[1].rgb +
                       w.z * a.colours[2].rgb + w.w * a.colours[3].rgb);
  return c * c;
}

// The four colours' average: the light all around.
vec3 auroraAmbient(AuroraDraw a) {
  return 0.25 * (a.colours[0].rgb + a.colours[1].rgb + a.colours[2].rgb + a.colours[3].rgb);
}
