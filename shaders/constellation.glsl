// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Signed distance to the rounded opening in the 256-unit brand drawing.
float play(vec2 p) {
  p.y = abs(p.y);
  vec2 e = vec2(32, -20);
  vec2 a = p - vec2(-10, 20);
  vec2 v = a - e * clamp(dot(a, e) / dot(e, e), 0.0, 1.0);
  return min(length(v), length(vec2(a.x, max(0.0, a.y)))) *
         (a.x >= 0.0 && dot(a, vec2(20, 32)) <= 0.0 ? -1.0 : 1.0) - 5.0;
}
