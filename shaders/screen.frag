#version 450
#extension GL_GOOGLE_include_directive : require
#ifdef TP10
#extension GL_EXT_nonuniform_qualifier : require
#endif

#include "screen.glsl"

#ifdef TP10
#define tex tp10Bands[0]  // a Q10C frame's luma (video.glsl), always kYuv
#else
layout(set = 0, binding = 0) uniform sampler2D tex;
#endif
layout(set = 0, binding = 1) uniform sampler2D chromaTex;  // kYuv
layout(constant_id = 0) const bool kRoomCapture = false;
// What tex holds (video.glsl's kSource...); -1: an image or planes, from the
// draw. A Y'CbCr image (2) is sampled from its only level.
layout(constant_id = 1) const int kSource = -1;
// Direct decoder frames, one tap with picture adjustments already in the
// conversion. Keep the footprint loops out of these pipelines.
layout(constant_id = 2) const bool kSingleTap = false;
int source() {
  if (kSource >= 0) return kSource;
  return (pc.draw.mode.y & kYuv) != 0u ? kSourcePlanes : kSourceImage;
}

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 fragColor;

// A regular grid can hit only the dark or only the light stripes of a
// moving pattern. Give each 2 x 2 block a fixed random offset (lowbias32,
// as in sky.frag). Stagger neighbouring rows and columns by half a cell
// so the four taps together cover all four quarters of a sample cell.
vec2 roomOffset() {
  uvec2 cell = uvec2(gl_FragCoord.xy);
  uvec2 block = cell >> 1;
  uint n = block.x * 0x9e3779b9u + block.y * 0x85ebca6bu + 7919u;
  n = (n ^ (n >> 16)) * 0x7feb352du;
  n = (n ^ (n >> 15)) * 0x846ca68bu;
  n ^= n >> 16;
  uvec2 pair = uvec2(n & 65535u, n >> 16) ^ ((cell.yx & 1u) << 15);
  return (vec2(pair) + 0.5) / 65536.0 - 0.5;
}

// The picture at uv (0..1 in this eye's part), kept m inside it, sampled
// with the gradients dx, dy: through the mipmaps, or without them over the
// pixel's footprint.
vec3 picture(vec2 uv, vec2 m, vec2 dx, vec2 dy, EyeData e, uint flags) {
  if (kSource == kSourceYcbcr || baseLevel(flags))
    return footprintSample(tex, chromaTex, source(), pc.draw.yuv, pc.draw.yuvMatrix, uv, dx, dy,
                           e.stereo, m, 1.0 - m, int(pc.draw.mode.z));
  vec2 eyeUv = e.stereo.zw + clamp(uv, m, 1.0 - m) * e.stereo.xy;
  return textureGrad(tex, eyeUv, dx * e.stereo.xy, dy * e.stereo.xy).rgb;
}

void main() {
  EyeData e = currentEye();
  uint flags = pc.draw.mode.y;
  // Half a texel inside this eye's part, so the other eye never bleeds in.
  vec2 m = 0.5 / (videoSize(tex, chromaTex) * e.stereo.xy);
  vec2 dx = dFdx(vUV), dy = dFdy(vUV);
  vec2 uv = vUV;
  if (kRoomCapture) {
    vec2 offset = roomOffset();
    uv += dx * offset.x + dy * offset.y;
  }
  vec3 c = kSingleTap ? videoTap(tex, chromaTex, e.stereo.zw + clamp(uv, m, 1.0 - m) * e.stereo.xy,
                                source(), pc.draw.yuv, pc.draw.yuvMatrix)
                      : adjustPicture(picture(uv, m, dx, dy, e, flags), pc.draw.adjust.xyz);
  c = applyLook(c, e, flags, gl_FragCoord.xy);
#ifdef SHARPEN
  // Only in the pipeline for it, as in surround.frag.
  float strength = pc.draw.adjust.w;
#else
  const float strength = 0.0;
#endif
  if (strength > 0.0) {
    // The picture one eye pixel to each side, as those pixels sample it
    // (it stops at the picture's edges).
    vec2 steps[4] = vec2[](-dFdxFine(vUV), dFdxFine(vUV), -dFdyFine(vUV), dFdyFine(vUV));
    vec2 pixels[4] = vec2[](vec2(-1.0, 0.0), vec2(1.0, 0.0), vec2(0.0, -1.0), vec2(0.0, 1.0));
    vec3 n[4];
    for (int i = 0; i < 4; ++i) {
      n[i] = applyLook(adjustPicture(picture(vUV + steps[i], m, dx, dy, e, flags),
                                     pc.draw.adjust.xyz),
                       e, flags, gl_FragCoord.xy + pixels[i]);
      n[i] = clamp(n[i], 0.0, 1.0);
    }
    c = sharpen(clamp(c, 0.0, 1.0), n[0], n[1], n[2], n[3], strength);
  }
  c += c * pc.draw.color.rgb;  // the colour balance
#ifdef HDR
  c = hdrDither(c, gl_FragCoord.xy);
#endif
  // The outline's last fragment fades out (its steps antialiased; the edge
  // moves half a fragment in): how far inside each edge, in fragments.
  // Worked out here, after the picture's reads: before them it measured
  // about 2% more GPU time per drawn frame on the Frame.
  vec2 inside = clamp(min(vUV, 1.0 - vUV) / (abs(dx) + abs(dy)), 0.0, 1.0);
  // Premultiplied by the opacity and that cover.
  fragColor = vec4(clamp(c, 0.0, 1.0), 1.0) * (pc.draw.color.a * inside.x * inside.y);
}
