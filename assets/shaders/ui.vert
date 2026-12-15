#version 450

// CUI's vertices, in pixels. See cui_vertex in cui.h.
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec2 a_local;
layout(location = 3) in vec2 a_half;
layout(location = 4) in vec4 a_radii;
layout(location = 5) in vec2 a_params; // border width or blur, then the shading mode
layout(location = 6) in vec4 a_color;
layout(location = 7) in vec4 a_bcolor;

layout(push_constant) uniform Constants {
  vec2 viewport; // pixels
} constants;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_local;
layout(location = 2) flat out vec2 v_half;
layout(location = 3) flat out vec4 v_radii;
layout(location = 4) flat out vec2 v_params;
layout(location = 5) out vec4 v_color;
layout(location = 6) flat out vec4 v_bcolor;

void main() {
  v_uv = a_uv;
  v_local = a_local;
  v_half = a_half;
  v_radii = a_radii;
  v_params = a_params;
  v_color = a_color;
  v_bcolor = a_bcolor;
  gl_Position = vec4(a_pos.x / constants.viewport.x * 2.0 - 1.0, a_pos.y / constants.viewport.y * 2.0 - 1.0, 0.0, 1.0);
}
