// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The screen's light on the near floor's tiles (src/screen_light.h), in one
// image: the diffuse light, part of SteamVR's map of 512 x 512 texels over
// 20 m, at the image's corner; beside it each eye's specular light, a texel
// per tile, kSpecularSize a side centred on the floor's origin in its axes,
// the right eye's under the left's.

const int kDiffuseSize = 192;
const float kDiffuseTexel = 20.0 / 512.0;  // metres
const int kSpecularSize = 139;
const float kSpecularHalf = 69.5;          // texels from its edge to the floor's origin
const vec2 kAtlasSize = vec2(kDiffuseSize + kSpecularSize, 2 * kSpecularSize);

ivec2 specularCorner(int eye) {
  return ivec2(kDiffuseSize, kSpecularSize * eye);
}
