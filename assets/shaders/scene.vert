#version 450

layout(set = 0, binding = 0) uniform Scene {
  mat4 view_projection;
  vec4 light_direction; // toward the light
  vec4 table;           // x = radius
} scene;

layout(push_constant) uniform Object {
  mat4 model;
  vec4 color;
  vec4 region; // offset.xy and scale.zw into the texture
  int material;
} object;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;

layout(location = 0) out vec3 out_normal;
layout(location = 1) out vec2 out_uv;
layout(location = 2) out vec3 out_world;

void main() {
  vec4 world = object.model * vec4(in_position, 1.0);
  gl_Position = scene.view_projection * world;
  out_normal = mat3(object.model) * in_normal;
  out_uv = in_uv;
  out_world = world.xyz;
}
