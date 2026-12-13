#version 450

layout(early_fragment_tests) in;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
  // The atlas alpha measures the screen's light, not transparency.
  outColor = vec4(texture(atlas, vUV).rgb, 1.0);
}
