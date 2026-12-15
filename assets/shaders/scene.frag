#version 450

// must match Material_Kind in golf_render.cpp
const int MATERIAL_FLAT = 0;
const int MATERIAL_CARD_FACE = 1;
const int MATERIAL_CARD_BACK = 2;
const int MATERIAL_WOOD = 3;

layout(set = 0, binding = 0) uniform Scene {
  mat4 view_projection;
  vec4 light_direction;
  vec4 table;
} scene;

layout(set = 0, binding = 1) uniform sampler2D card_faces;
layout(set = 0, binding = 2) uniform sampler2D card_back;

layout(push_constant) uniform Object {
  mat4 model;
  vec4 color;
  vec4 region;
  int material;
} object;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec3 in_world;

layout(location = 0) out vec4 out_color;

float hash(vec2 p) {
  return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float noise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x),
             mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}

// long grain along X, in planks
vec3 wood(vec3 p) {
  float plank = floor(p.z / 2.6);
  vec2 q = vec2(p.x + plank * 7.3, p.z);
  float grain = noise(q * vec2(0.35, 5.0)) * 0.6 + noise(q * vec2(0.9, 17.0)) * 0.4;
  vec3 color = mix(vec3(0.36, 0.23, 0.13), vec3(0.55, 0.38, 0.22), grain);
  color *= 0.92 + 0.16 * hash(vec2(plank, 1.0));
  float seam = fract(p.z / 2.6);
  color *= mix(0.75, 1.0, smoothstep(0.0, 0.012, min(seam, 1.0 - seam)));
  return color;
}

void main() {
  float diffuse = max(dot(normalize(in_normal), normalize(scene.light_direction.xyz)), 0.0);
  float light = 0.62 + 0.43 * diffuse; // soft ambient and one directional light

  vec4 color = object.color;
  if (object.material == MATERIAL_CARD_FACE) {
    color = texture(card_faces, in_uv * object.region.zw + object.region.xy);
  } else if (object.material == MATERIAL_CARD_BACK) {
    color = texture(card_back, in_uv);
  } else if (object.material == MATERIAL_WOOD) {
    // brightest in the middle of the table
    float from_center = length(in_world.xz) / scene.table.x;
    color = vec4(wood(in_world) * mix(1.12, 0.72, smoothstep(0.0, 1.0, from_center)), 1.0);
  } else {
    // flat colors: highlights stay bright, everything else is lit
    if (object.region.x > 0.0)
      light = 1.0;
  }

  out_color = vec4(min(color.rgb * light, vec3(1.0)), color.a);
}
