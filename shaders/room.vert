#version 450

layout(push_constant) uniform Push {
  layout(offset = 0) mat4 clipFromRoom;
} pc;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUV;
layout(location = 0) out vec2 vUV;

void main() {
  gl_Position = pc.clipFromRoom * vec4(aPosition, 1.0);
  vUV = aUV;
}
