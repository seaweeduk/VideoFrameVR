// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Shared by the video's shaders (surround.frag, screen.vert/frag).

#include "common.glsl"

// Full precision unless a variable says otherwise (yuvToRgb's mediump).
precision highp float;
precision highp int;

// HDR: the builds for HDR frames (the eye shaders', the depth patch's).
#ifdef HDR
#include "hdr.glsl"
#endif

// Draw flags (VideoFlag in scene_renderer.h).
const uint kFlip = 1u;          // the picture is shown upside down
const uint kBaseLevel = 2u;     // the texture is sampled from its full-size level: plain bilinear
const uint kLook = 4u;          // tone curve and vignette
const uint kKeyGreen = 8u;      // passthrough: what shows the room is drawn in key green
const uint kAlphaOut = 16u;     // passthrough: ... is transparent (premultiplied alpha)
const uint kPackedAlpha = 32u;  // DeoVR's packed alpha mask
const uint kChromaKey = 64u;    // a green screen keyed here
const uint kCorrect = 128u;     // stereo correction (EyeData.viewer) applies
const uint kYuv = 512u;         // a decoded frame: the texture is its luma, binding 1 its chroma
const uint kTvGamma = 1024u;    // TV gamma, BT.1886's plain 2.4 power instead of sRGB's curve
const uint kPhoto = 2048u;      // a photo: brightness etc. as adjustPicture() applies them
// 4096: VideoFlag::kColourKey, a flat background keyed, read by C++ alone (it
// has pipelines of its own, surround.frag's COLOUR_KEY build).
#ifdef HDR
const uint kHlg = 8192u;        // HDR: HLG signals, not PQ
#endif

// The draw's flags (above), from its push constants: each shader defines it.
uint drawFlags();

// Passthrough key colour: pure green background, which the Frame's
// camera keyer replaces with the room.
const vec3 kKeyColor = vec3(0.0, 1.0, 0.0);

// Up to this many texels per pixel, one bilinear tap (as 1.60x Resolution on
// the Frame, where it looked right); the spread grows from there over the
// next quarter texel, so the blur changes smoothly across the picture.
const float kFootprintStart = 1.15;
// A pixel spanning more texels than this straddles a jump in the picture
// (a cubemap's face edge): one tap.
const float kFootprintJump = 64.0;

// Taps along one side of a pixel that spans `texels` (footprintSample), and
// how far apart the first and last are, in texels: spread as a box filter
// over the pixel, n taps at the midpoints of n equal parts.
int footprintTaps(float texels, int maxTaps, out float span) {
  int n = texels > kFootprintStart ? clamp(int(ceil(texels)), 1, maxTaps) : 1;
  span = n > 1 ? texels * float(n - 1) / float(n) *
                     min((texels - kFootprintStart) * 4.0, 1.0)
               : 0.0;
  return n;
}

// What mpv draws from a decoded frame's planes (DirectVideo::computeColor),
// display values: y, c as sampled; range: luma scale and offset, chroma scale
// and offset; k: Kr, Kb. In half precision (the planes hold 10 bits at most):
// on the Frame full precision takes fewer instructions but runs the NV12 eye
// passes about 2% slower.
// An HDR build (HDR) converts in full precision: PQ's dark end needs it.
#ifdef HDR
#define YUV_P highp
#else
#define YUV_P mediump
#endif
YUV_P vec3 yuvToRgb(YUV_P float y, YUV_P vec2 c, YUV_P vec4 range, YUV_P vec2 k) {
  y = y * range.x + range.y;
  c = c * range.z + range.w;
  YUV_P float kg = 1.0 - k.x - k.y;
  return vec3(y + 2.0 * (1.0 - k.x) * c.y,
              y - (2.0 * k.y * (1.0 - k.y) * c.x + 2.0 * k.x * (1.0 - k.x) * c.y) / kg,
              y + 2.0 * (1.0 - k.y) * c.x);
}

#ifdef TP10
// A Q10C decoder frame (DirectVideo, docs/vulkan-renderer.md 11), in the
// pipelines for it: its luma rows in overlapping bands, each a TP10 texture
// of at most 2^24 samples; its chroma whole at binding 1. A full band has
// tp10Bands[0]'s rows, band k starts at k times half of that (in 64-row
// tiles), and the last ends at the picture's bottom. A lookup reads the band
// whose middle is nearest, which reaches at least a quarter band beyond it.
layout(set = 0, binding = 0) uniform sampler2D tp10Bands[8];

float tp10Luma(sampler2D chroma, vec2 p) {
  float h = float(2 * textureSize(chroma, 0).y), full = float(textureSize(tp10Bands[0], 0).y);
#ifdef TP10_SCREEN
  // Keep the general lookup's row rounding. Testing full == h in the
  // shader instead of at import slowed multiband frames on the Frame.
  if (kSingleBand) return textureLod(tp10Bands[0], vec2(p.x, (p.y * h) / h), 0.0).r;
#endif
  float step = floor(full / 128.0) * 64.0;
  float row = p.y * h;
#ifdef TP10_FRONT
  // Stop at the nearest band or the last one, whichever comes first.
  // importTp10 needs h/2 <= full for chroma. With multiple bands, full
  // is 2*step or 2*step+64 and step >= 64, so full+3*step covers h.
  if (TP10_FRONT) {
    float band = row / step - 0.5;
    if (h <= full || band < 1.0)
      return textureLod(tp10Bands[0], vec2(p.x, row / full), 0.0).r;
    if (h <= full + step || band < 2.0)
      return textureLod(tp10Bands[1], vec2(p.x, (row - step) / min(full, h - step)), 0.0).r;
    if (h <= full + 2.0 * step || band < 3.0)
      return textureLod(tp10Bands[2], vec2(p.x, (row - 2.0 * step) / min(full, h - 2.0 * step)), 0.0).r;
    return textureLod(tp10Bands[3], vec2(p.x, (row - 3.0 * step) / (h - 3.0 * step)), 0.0).r;
  }
#endif
  int last = full < h ? int(ceil((h - full) / step)) : 0;
  int k = clamp(int(floor(row / step - 0.5)), 0, last);
  float row0 = float(k) * step;
  vec2 at = vec2(p.x, (row - row0) / min(full, h - row0));
  return textureLod(tp10Bands[nonuniformEXT(k)], at, 0.0).r;
}
#endif

// The size in texels of the picture whose luma (or image) tex is, and
// whether it is sampled from its full-size level (kBaseLevel): always for a
// Q10C frame. Macros: the other pipelines' code stays as it was.
#ifdef TP10
#define videoSize(tex, chroma) vec2(textureSize(tp10Bands[0], 0).x, 2 * textureSize(chroma, 0).y)
#define baseLevel(flags) true
#else
#define videoSize(tex, chroma) vec2(textureSize(tex, 0))
#define baseLevel(flags) (((flags) & kBaseLevel) != 0u)
#endif

// What tex holds (videoTap): an RGBA image (mpv's), a decoded frame's luma
// (its chroma at binding 1), or a decoded frame through a Y'CbCr sampler with
// an identity conversion, whose one lookup returns Cr, Y, Cb. A Q10C frame's
// TP10 bands are built apart (TP10).
const int kSourceImage = 0;
const int kSourcePlanes = 1;
const int kSourceYcbcr = 2;

// The picture at p (texture coordinates) from its full-size level, bilinear,
// linear colour: the image, or a decoded frame as mpv would have drawn it
// into the sRGB image the other path samples. range as yuvToRgb's; matrix:
// Kr, Kb, then the chroma lookup's offset (planes).
// ... a decoded frame's display values, as mpv draws them (not an image's).
// An HDR build's are PQ signals, always BT.2020's matrix (matrix.xy holds
// the tone curve's values instead: hdrToSdr).
#ifdef HDR
#define videoKrKb(matrix) vec2(0.2627, 0.0593)
#else
#define videoKrKb(matrix) (matrix).xy
#endif
YUV_P vec3 videoDisplay(sampler2D tex, sampler2D chroma, vec2 p, int source, vec4 range,
                          vec4 matrix) {
  // Lookups at full precision: half precision ones move the taps.
  float y;
  vec2 c;
#ifdef TP10
#ifdef TP10_FRONT
  // Start the independent chroma read before choosing a luma band. On the
  // Frame this hides part of the texture latency in the band lookup.
  if (TP10_FRONT) {
    c = textureLod(chroma, p + matrix.zw, 0.0).rg;
    y = tp10Luma(chroma, p);
  } else
#endif
  {
    y = tp10Luma(chroma, p);
    c = textureLod(chroma, p + matrix.zw, 0.0).rg;
  }
#else
  if (source == kSourceYcbcr) {
    vec3 s = textureLod(tex, p, 0.0).rgb;
    y = s.g;
    c = s.br;
  } else {
    y = textureLod(tex, p, 0.0).r;
    c = textureLod(chroma, p + matrix.zw, 0.0).rg;
  }
#endif
  return clamp(yuvToRgb(y, c, range, videoKrKb(matrix)), 0.0, 1.0);
}

vec3 videoTap(sampler2D tex, sampler2D chroma, vec2 p, int source, vec4 range, vec4 matrix) {
#ifdef HDR
  return hdrToSdr(videoDisplay(tex, chroma, p, source, range, matrix), matrix.xy,
                  (drawFlags() & kHlg) != 0u);
#else
#ifndef TP10
  if (source == kSourceImage) return textureLod(tex, p, 0.0).rgb;
#endif
  mediump vec3 e = videoDisplay(tex, chroma, p, source, range, matrix);
  // To linear light as mpv's image would be sampled: sRGB's curve, or with TV
  // gamma, the 2.4 power mpv converts BT.1886 video with (the same work).
  bool tv = (drawFlags() & kTvGamma) != 0u;
  float a = tv ? 0.0 : 0.055, toe = tv ? 0.0 : 0.04045;
  return mix(e / 12.92, pow((e + a) / (1.0 + a), vec3(2.4)), step(vec3(toe), e));
#endif
}

// The picture at uv (0..1 in this eye's part, `stereo` as EyeData's) from
// its full-size level, averaged over what this pixel covers: uv moves by dx
// and dy to the next pixel. Bilinear alone shimmers once a pixel spans more
// than a texel (8K video in a 2160 eye image): the pixel takes a grid of
// bilinear taps over its footprint instead, at most `maxTaps` per side, so
// fine lines blend to their average instead of flickering. maxTaps is the
// Anti-shimmer setting (anti_shimmer.h), from the draw's push constants: 1
// is one bilinear tap whatever the footprint. Magnified or about
// 1:1 it is one bilinear tap as before. No mipmaps, so nothing extra per video
// frame. Taps stay within lo..hi. Linear colour. chroma, source, range,
// matrix: videoTap's.
vec3 footprintSample(sampler2D tex, sampler2D chroma, int source, vec4 range, vec4 matrix, vec2 uv,
                     vec2 dx, vec2 dy, vec4 stereo, vec2 lo, vec2 hi, int maxTaps) {
  if (maxTaps <= 1)
    return videoTap(tex, chroma, stereo.zw + clamp(uv, lo, hi) * stereo.xy, source, range, matrix);
  vec2 size = videoSize(tex, chroma) * stereo.xy;
  float lx = length(dx * size), ly = length(dy * size);
  if (max(lx, ly) > kFootprintJump) lx = ly = 1.0;
  float spanX, spanY;
  int nx = footprintTaps(lx, maxTaps, spanX), ny = footprintTaps(ly, maxTaps, spanY);
  if (nx * ny == 1)
    return videoTap(tex, chroma, stereo.zw + clamp(uv, lo, hi) * stereo.xy, source, range, matrix);
  // From one end to the other, in steps along dx and dy.
  vec2 stepX = nx > 1 ? dx * (spanX / lx / float(nx - 1)) : vec2(0.0);
  vec2 stepY = ny > 1 ? dy * (spanY / ly / float(ny - 1)) : vec2(0.0);
  vec2 first = uv - 0.5 * (stepX * float(nx - 1) + stepY * float(ny - 1));
  vec3 sum = vec3(0.0);
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) {
      vec2 p = clamp(first + stepX * float(i) + stepY * float(j), lo, hi);
      sum += videoTap(tex, chroma, stereo.zw + p * stereo.xy, source, range, matrix);
    }
  return sum / float(nx * ny);
}

// Brightness, contrast and saturation (each -1..1) for pictures mpv does not
// adjust (photos).
vec3 adjustPicture(vec3 c, vec3 adjust) {
  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = mix(vec3(l), c, 1.0 + adjust.z);
  c = (c - 0.18) * (1.0 + adjust.y) + 0.18;
  return max(c * exp2(adjust.x * 1.5), 0.0);
}

// Tone look (docs/video-sharpness.md):
// linear light brightened by a third of a stop with a little more contrast,
// falling off softly towards the edges of the eye image. p: the pixel's
// position in the eye image, -1..1.
vec3 toneLook(vec3 c, vec2 p) {
  float v = 1.0 / (1.0 + 0.16 * dot(p, p));
  return 1.26 * pow(max(c, 0.0), vec3(1.08)) * (v * v);
}

// The tone look where the draw's flags have it, at fragCoord: the position
// in the framebuffer being worked out (gl_FragCoord.xy, or a sharpening
// neighbour's). The common surround pipelines pass toneLook() vNdc from the
// vertex stage instead: on the Frame reading gl_FragCoord and working the
// position out took a third of the look's time.
vec3 applyLook(vec3 c, EyeData e, uint flags, vec2 fragCoord) {
  if ((flags & kLook) == 0u) return c;
  return toneLook(c, (fragCoord - e.area.xy) / e.area.zw * 2.0 - 1.0);
}

// Sharpening (docs/video-sharpness.md), as the old pass over the finished eye
// image did it, from the picture at this pixel (c) and one eye pixel left,
// right, up and down: the pixel's brightness moves away from the average of
// its four neighbours by `strength` times the difference, in display values,
// limited to ±0.1 so hard edges get no strong halos. The change is the same
// for R, G and B, so hue stays. Display values in, linear colour out.
vec3 sharpenDisplay(vec3 e, vec3 l, vec3 r, vec3 u, vec3 d, float strength) {
  const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
  float around = 0.25 * (dot(l, kLuma) + dot(r, kLuma) + dot(u, kLuma) + dot(d, kLuma));
  float boost = clamp(strength * (dot(e, kLuma) - around), -0.1, 0.1);
  return srgbToLinear(clamp(e + boost, 0.0, 1.0));
}

// The same for inputs already in linear colour (0..1).
vec3 sharpen(vec3 c, vec3 l, vec3 r, vec3 u, vec3 d, float strength) {
  return sharpenDisplay(linearToSrgb(c), linearToSrgb(l), linearToSrgb(r), linearToSrgb(u),
                        linearToSrgb(d), strength);
}

// How much of a pixel stays (1) or is cut (0) by the green screen key
// (x = how green is cut away, y = half the width of the soft edge around
// that). Its greenness is measured whatever its brightness (display values):
// 0 for grey, skin or hair, about 0.6 to 0.75 for a green screen, lit or in
// shadow.
float chromaAlpha(vec3 e, vec4 chroma) {
  float green = (e.g - max(e.r, e.b)) / max(e.g, 0.04);
  return 1.0 - smoothstep(chroma.x - chroma.y, chroma.x + chroma.y, green);
}

// What stays of a keyed pixel loses its green tint (hair edges lit by the
// screen): green no higher than red or blue, with more spill removal (0..2)
// their average, and beyond that pushed below it by as much as it was above,
// so only tinted pixels change.
vec3 removeSpill(vec3 e, float spill) {
  float limit = mix(max(e.r, e.b) + 0.02, 0.5 * (e.r + e.b), min(spill, 1.0));
  if (e.g > limit) e.g = max(limit - max(spill - 1.0, 0.0) * (e.g - limit), 0.0);
  return e;
}

// A flat background's colour (display RGB), packed by C++ as 8-bit red,
// green and blue in the low 24 bits of a float in 0.5..2.
vec3 keyColour(float packed) {
  uint u = floatBitsToUint(packed);
  return vec3(float(u & 255u), float((u >> 8) & 255u), float((u >> 16) & 255u)) / 255.0;
}

// A display colour as the colour key compares it: BT.601 luma at a third
// (brightness counts less than colour, so shading matters less, yet black
// can still be keyed), and the colour differences U and V.
float keyLuma(vec3 e) { return dot(e, vec3(0.299, 0.587, 0.114)); }
vec3 keySpace(vec3 e) {
  return vec3(keyLuma(e) / 3.0, dot(e, vec3(-0.169, -0.331, 0.5)),
              dot(e, vec3(0.5, -0.419, -0.081)));
}

// How far the display colour e is from a flat background's (keyRgb) as its
// key compares them, squared.
float keyDistance2(vec3 e, vec3 keyRgb) {
  vec3 d = keySpace(e - keyRgb);
  return dot(d, d);
}

// How much of a pixel stays (1) or is cut (0) by a flat background's key
// at that distance: cut within x of it, then fading in over y.
float colourAlpha(float distance, vec4 chroma) {
  return clamp((distance - chroma.x) / chroma.y, 0.0, 1.0);
}

// The colour key's mask images (KeyMask), this many texels on each side. A
// macro: other shaders' code stays as it was.
#define kKeyMaskSize 2048.0

// A kept pixel's tint of a flat background (keyRgb, display values): how
// far the part of its colour (apart from luma) towards the key's, along
// axis, is more than three times the rest of its colour. Spill removal
// takes that out (e - excess * axis, clamped), so luma stays; a grey key
// (black) has no colour to take out (0).
float keySpill(vec3 e, vec3 keyRgb, out vec3 axis) {
  axis = keyRgb - keyLuma(keyRgb);
  float size = length(axis);
  if (size < 1e-4) return 0.0;
  axis /= size;
  vec3 colour = e - keyLuma(e);
  float along = dot(colour, axis);
  return max(along - 3.0 * length(colour - along * axis), 0.0);
}
