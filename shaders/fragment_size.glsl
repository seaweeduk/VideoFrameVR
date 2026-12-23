// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Each module can declare only the capability enabled on its device.
#ifdef ATTACHMENT_RATE
#extension GL_EXT_fragment_shading_rate : require
ivec2 fragmentSize() {
  // The final shading rate encodes log2(width) in bits 3:2 and log2(height) in 1:0.
  return ivec2(1 << ((gl_ShadingRateEXT >> 2) & 3), 1 << (gl_ShadingRateEXT & 3));
}
#else
#extension GL_EXT_fragment_invocation_density : require
ivec2 fragmentSize() { return gl_FragSizeEXT; }
#endif
