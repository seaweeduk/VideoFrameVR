// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// The pointer draw's fields, read by pointer.glsl (PointerDraw) and
// scene_renderer.h (PointerPush), where vec4 and uvec4 are float[4] and
// uint32_t[4]: a field added here is in both. GLSL starts each vec4 on a
// 16-byte boundary and C++ doesn't, so keep them there.
  vec4 corners[4];  // xyz, local space
  vec4 color;       // premultiplied, linear
  uvec4 mode;       // x: flags (kPointerDot, kPointerBeam); no flags fills the whole quad
