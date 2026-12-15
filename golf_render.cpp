//
// Draws the table. Everything on the GPU is created once, at boot.
//

#include "scene.vert.h" // SPIR-V built from assets/shaders by build.bat
#include "scene.frag.h"

// must match scene.frag
enum Material_Kind {
  MATERIAL_FLAT,
  MATERIAL_CARD_FACE,
  MATERIAL_CARD_BACK,
  MATERIAL_WOOD,
};

struct Scene_Uniforms {
  Matrix_4x4 view_projection;
  Vector4 light_direction;
  Vector4 table;
};

struct Object_Constants {
  Matrix_4x4 model;
  Vector4 color;
  Vector4 region;
  s32 material;
};
static_assert(sizeof(Object_Constants) <= 128, "128 bytes of push constants are guaranteed");

#define MAX_MESH_VERTICES 4096
#define TABLE_SEGMENTS    96

// The card faces atlas holds 0 to 12 then -5, seven to a row,
// in cells an eighth of its width and a third of its height.
#define ATLAS_PER_ROW     7
#define ATLAS_CELL_WIDTH  (1.0f / 8.0f)
#define ATLAS_CELL_HEIGHT (1.0f / 3.0f)

struct Renderer {
  Vk_Buffer vertex_buffer;
  Mesh card_face;
  Mesh card_side;
  Mesh table_top;
  Mesh table_rim;

  Vk_Image card_faces;
  Vk_Image card_back;
  VkSampler sampler;

  Vk_Buffer uniforms[VK_FRAMES_IN_FLIGHT];

  VkDescriptorSetLayout set_layout;
  VkDescriptorPool descriptor_pool;
  VkDescriptorSet sets[VK_FRAMES_IN_FLIGHT];
  VkPipelineLayout pipeline_layout;
  VkPipeline pipeline;
};

// a unit disc at y = 0 and its edge down to y = -1
internal void
render_make_table(Vertex_List *list, Mesh *top, Mesh *rim) {
  top->first_vertex = list->count;
  for (u32 i = 0; i < TABLE_SEGMENTS; i++) {
    float32 a = 2.0f * PI * i / TABLE_SEGMENTS;
    float32 b = 2.0f * PI * (i + 1) / TABLE_SEGMENTS;
    Vector3 up = { 0, 1, 0 };
    vertex_push(list, { { 0, 0, 0 }, up, {} });
    vertex_push(list, { { sinf(a), 0, cosf(a) }, up, {} });
    vertex_push(list, { { sinf(b), 0, cosf(b) }, up, {} });
  }
  top->vertex_count = list->count - top->first_vertex;

  rim->first_vertex = list->count;
  for (u32 i = 0; i < TABLE_SEGMENTS; i++) {
    float32 a = 2.0f * PI * i / TABLE_SEGMENTS;
    float32 b = 2.0f * PI * (i + 1) / TABLE_SEGMENTS;
    Vector3 na = { sinf(a), 0, cosf(a) };
    Vector3 nb = { sinf(b), 0, cosf(b) };
    Vector3 down = { 0, -1, 0 };
    vertex_push(list, { na, na, {} });
    vertex_push(list, { na + down, na, {} });
    vertex_push(list, { nb, nb, {} });
    vertex_push(list, { nb, nb, {} });
    vertex_push(list, { na + down, na, {} });
    vertex_push(list, { nb + down, nb, {} });
  }
  rim->vertex_count = list->count - rim->first_vertex;
}

// records one-off transfer commands, only at boot
internal VkCommandBuffer
render_begin_upload(Vk_Context *vk) {
  Vk_Frame *frame = &vk->frames[0];
  vkResetCommandPool(vk->device, frame->command_pool, 0);

  VkCommandBufferBeginInfo info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
  info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (!VK_CHECK(vkBeginCommandBuffer(frame->command_buffer, &info)))
    return VK_NULL_HANDLE;
  return frame->command_buffer;
}

// submits them and waits
internal bool8
render_end_upload(Vk_Context *vk, VkCommandBuffer cmd) {
  if (!VK_CHECK(vkEndCommandBuffer(cmd)))
    return false;

  VkCommandBufferSubmitInfo command_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
  command_info.commandBuffer = cmd;
  VkSubmitInfo2 submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
  submit.commandBufferInfoCount = 1;
  submit.pCommandBufferInfos = &command_info;

  return VK_CHECK(vkQueueSubmit2(vk->queue, 1, &submit, VK_NULL_HANDLE))
      && VK_CHECK(vkQueueWaitIdle(vk->queue));
}

internal bool8
render_create_staging(Vk_Context *vk, const void *data, u64 size, Vk_Buffer *staging) {
  if (!vk_create_buffer(vk, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging))
    return false;
  SDL_memcpy(staging->mapped, data, size);
  return true;
}

internal bool8
render_upload_vertices(Vk_Context *vk, const Vertex_List *list, Vk_Buffer *out) {
  u64 size = (u64)list->count * sizeof(Vertex);

  Vk_Buffer staging = {};
  bool8 ok = render_create_staging(vk, list->vertices, size, &staging)
          && vk_create_buffer(vk, size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, out);
  if (ok) {
    VkCommandBuffer cmd = render_begin_upload(vk);
    ok = cmd != VK_NULL_HANDLE;
    if (ok) {
      VkBufferCopy region = { 0, 0, size };
      vkCmdCopyBuffer(cmd, staging.buffer, out->buffer, 1, &region);
      ok = render_end_upload(vk, cmd);
    }
  }

  vk_destroy_buffer(vk, &staging);
  return ok;
}

// fills an image from the staging buffer, then halves it down into its mipmaps
internal void
render_record_texture(VkCommandBuffer cmd, VkBuffer staging, VkImage image, u32 width, u32 height, u32 mips) {
  vk_image_barrier(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                   VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT, 0, mips);

  VkBufferImageCopy region = {};
  region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
  region.imageExtent = { width, height, 1 };
  vkCmdCopyBufferToImage(cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

  s32 w = (s32)width, h = (s32)height;
  for (u32 level = 0; level < mips; level++) {
    vk_image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT, level, 1);

    if (level + 1 < mips) {
      s32 next_w = SDL_max(w / 2, 1), next_h = SDL_max(h / 2, 1);
      VkImageBlit blit = {};
      blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
      blit.srcOffsets[1] = { w, h, 1 };
      blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level + 1, 0, 1 };
      blit.dstOffsets[1] = { next_w, next_h, 1 };
      vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
      w = next_w;
      h = next_h;
    }
  }

  vk_image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT, 0, mips);
}

internal bool8
render_load_texture(Vk_Context *vk, const char *name, u32 max_mips, Vk_Image *out) {
  SDL_Surface *surface = load_image(name);
  if (!surface)
    return false;

  u32 width = (u32)surface->w, height = (u32)surface->h;
  u32 row_size = width * 4;
  u32 mips = 1;
  for (u32 size = SDL_max(width, height); size > 1 && mips < max_mips; size /= 2) {
    mips++;
  }

  Vk_Buffer staging = {};
  bool8 ok = vk_create_buffer(vk, (u64)row_size * height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &staging);
  if (ok) {
    // the surface may pad its rows
    for (u32 y = 0; y < height; y++) {
      SDL_memcpy((u8 *)staging.mapped + (u64)y * row_size, (u8 *)surface->pixels + (u64)y * surface->pitch, row_size);
    }
    ok = vk_create_image(vk, width, height, mips, VK_SAMPLE_COUNT_1_BIT, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, out);
  }
  SDL_DestroySurface(surface);

  if (ok) {
    VkCommandBuffer cmd = render_begin_upload(vk);
    ok = cmd != VK_NULL_HANDLE;
    if (ok) {
      render_record_texture(cmd, staging.buffer, out->image, width, height, mips);
      ok = render_end_upload(vk, cmd);
    }
  }

  vk_destroy_buffer(vk, &staging);
  return ok;
}

internal bool8
render_create_descriptors(Vk_Context *vk, Renderer *r) {
  VkSamplerCreateInfo sampler_info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = VK_LOD_CLAMP_NONE;
  sampler_info.anisotropyEnable = vk->max_anisotropy > 0;
  sampler_info.maxAnisotropy = vk->max_anisotropy;
  if (!VK_CHECK(vkCreateSampler(vk->device, &sampler_info, NULL, &r->sampler)))
    return false;

  VkDescriptorSetLayoutBinding bindings[3] = {};
  bindings[0] = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
  bindings[1] = { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
  bindings[2] = { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };

  VkDescriptorSetLayoutCreateInfo layout_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
  layout_info.bindingCount = ARRAY_COUNT(bindings);
  layout_info.pBindings = bindings;
  if (!VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &layout_info, NULL, &r->set_layout)))
    return false;

  VkDescriptorPoolSize sizes[2] = {
    { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_FRAMES_IN_FLIGHT },
    { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * VK_FRAMES_IN_FLIGHT },
  };
  VkDescriptorPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
  pool_info.maxSets = VK_FRAMES_IN_FLIGHT;
  pool_info.poolSizeCount = ARRAY_COUNT(sizes);
  pool_info.pPoolSizes = sizes;
  if (!VK_CHECK(vkCreateDescriptorPool(vk->device, &pool_info, NULL, &r->descriptor_pool)))
    return false;

  for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
    if (!vk_create_buffer(vk, sizeof(Scene_Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &r->uniforms[i]))
      return false;

    VkDescriptorSetAllocateInfo allocate = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    allocate.descriptorPool = r->descriptor_pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &r->set_layout;
    if (!VK_CHECK(vkAllocateDescriptorSets(vk->device, &allocate, &r->sets[i])))
      return false;

    VkDescriptorBufferInfo buffer_info = { r->uniforms[i].buffer, 0, sizeof(Scene_Uniforms) };
    VkDescriptorImageInfo faces_info = { r->sampler, r->card_faces.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo back_info = { r->sampler, r->card_back.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

    VkWriteDescriptorSet writes[3] = {};
    for (u32 w = 0; w < ARRAY_COUNT(writes); w++) {
      writes[w].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[w].dstSet = r->sets[i];
      writes[w].dstBinding = w;
      writes[w].descriptorCount = 1;
      writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].pBufferInfo = &buffer_info;
    writes[1].pImageInfo = &faces_info;
    writes[2].pImageInfo = &back_info;
    vkUpdateDescriptorSets(vk->device, ARRAY_COUNT(writes), writes, 0, NULL);
  }

  return true;
}

internal bool8
render_create_shader(Vk_Context *vk, const u32 *code, u64 size, VkShaderModule *out) {
  VkShaderModuleCreateInfo info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
  info.codeSize = size;
  info.pCode = code;
  return VK_CHECK(vkCreateShaderModule(vk->device, &info, NULL, out));
}

internal bool8
render_create_pipeline(Vk_Context *vk, Renderer *r) {
  VkPushConstantRange push = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Object_Constants) };
  VkPipelineLayoutCreateInfo layout_info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
  layout_info.setLayoutCount = 1;
  layout_info.pSetLayouts = &r->set_layout;
  layout_info.pushConstantRangeCount = 1;
  layout_info.pPushConstantRanges = &push;
  if (!VK_CHECK(vkCreatePipelineLayout(vk->device, &layout_info, NULL, &r->pipeline_layout)))
    return false;

  VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
  bool8 ok = render_create_shader(vk, scene_vert_spv, sizeof(scene_vert_spv), &vertex)
          && render_create_shader(vk, scene_frag_spv, sizeof(scene_frag_spv), &fragment);

  VkPipelineShaderStageCreateInfo stages[2] = {};
  stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", NULL };
  stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", NULL };

  VkVertexInputBindingDescription binding = { 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
  VkVertexInputAttributeDescription attributes[3] = {
    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, (u32)offsetof(Vertex, position) },
    { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, (u32)offsetof(Vertex, normal) },
    { 2, 0, VK_FORMAT_R32G32_SFLOAT,    (u32)offsetof(Vertex, uv) },
  };
  VkPipelineVertexInputStateCreateInfo vertex_input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
  vertex_input.vertexBindingDescriptionCount = 1;
  vertex_input.pVertexBindingDescriptions = &binding;
  vertex_input.vertexAttributeDescriptionCount = ARRAY_COUNT(attributes);
  vertex_input.pVertexAttributeDescriptions = attributes;

  VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
  multisample.rasterizationSamples = VK_SAMPLES;

  VkPipelineDepthStencilStateCreateInfo depth = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
  depth.depthTestEnable = VK_TRUE;
  depth.depthWriteEnable = VK_TRUE;
  depth.depthCompareOp = VK_COMPARE_OP_LESS;

  VkPipelineColorBlendAttachmentState blend_attachment = {};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;

  VkDynamicState dynamic_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
  VkPipelineDynamicStateCreateInfo dynamic = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
  dynamic.dynamicStateCount = ARRAY_COUNT(dynamic_states);
  dynamic.pDynamicStates = dynamic_states;

  VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &vk->surface_format.format;
  rendering.depthAttachmentFormat = VK_DEPTH_FORMAT;

  VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
  info.pNext = &rendering;
  info.stageCount = ARRAY_COUNT(stages);
  info.pStages = stages;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = r->pipeline_layout;

  ok = ok && VK_CHECK(vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &info, NULL, &r->pipeline));

  vkDestroyShaderModule(vk->device, vertex, NULL);
  vkDestroyShaderModule(vk->device, fragment, NULL);
  return ok;
}

internal bool8
render_init(Vk_Context *vk, Renderer *r) {
  Arena_Temp temp = arena_temp_begin(vk->scratch);

  Vertex_List list = {};
  list.capacity = MAX_MESH_VERTICES;
  list.vertices = ARENA_PUSH_ARRAY(vk->scratch, Vertex, list.capacity);

  bool8 ok = load_obj(vk->scratch, "geometry/card/card.obj", &list, &r->card_face)
          && load_obj(vk->scratch, "geometry/card/card_side.obj", &list, &r->card_side);
  if (ok) {
    render_make_table(&list, &r->table_top, &r->table_rim);
    ok = render_upload_vertices(vk, &list, &r->vertex_buffer);
  }
  arena_temp_end(temp);

  // the atlas stops early so neighbouring cards do not bleed into each other
  return ok
      && render_load_texture(vk, "atlases/cards.png", 5, &r->card_faces)
      && render_load_texture(vk, "bitmaps/back.png", 16, &r->card_back)
      && render_create_descriptors(vk, r)
      && render_create_pipeline(vk, r);
}

// Safe to call after a partial render_init(), and before vk_shutdown().
internal void
render_shutdown(Vk_Context *vk, Renderer *r) {
  if (!vk->device || !vkDeviceWaitIdle || !vkDestroyPipeline)
    return;
  vkDeviceWaitIdle(vk->device);

  vkDestroyPipeline(vk->device, r->pipeline, NULL);
  vkDestroyPipelineLayout(vk->device, r->pipeline_layout, NULL);
  vkDestroyDescriptorPool(vk->device, r->descriptor_pool, NULL);
  vkDestroyDescriptorSetLayout(vk->device, r->set_layout, NULL);
  vkDestroySampler(vk->device, r->sampler, NULL);
  for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
    vk_destroy_buffer(vk, &r->uniforms[i]);
  }
  vk_destroy_image(vk, &r->card_faces);
  vk_destroy_image(vk, &r->card_back);
  vk_destroy_buffer(vk, &r->vertex_buffer);
}

internal Vector4
render_color(Color_RGBA color) {
  return { color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f };
}

internal void
render_mesh(VkCommandBuffer cmd, const Renderer *r, Mesh mesh, const Object_Constants *object) {
  vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(*object), object);
  vkCmdDraw(cmd, mesh.vertex_count, 1, mesh.first_vertex, 0);
}

internal void
render_card(VkCommandBuffer cmd, const Renderer *r, const Table_Card *card) {
  Matrix_4x4 base = multiply(translation_m4x4(card->position),
                             multiply(rotation_y_m4x4(card->yaw), rotation_z_m4x4(card->roll)));
  float32 half = card->thickness / 2.0f;

  Object_Constants object = {};

  // the face, on top until the card rolls over
  object.model = multiply(base, translation_m4x4({ 0, half, 0 }));
  object.material = MATERIAL_CARD_FACE;
  object.region = { (card->face % ATLAS_PER_ROW) * ATLAS_CELL_WIDTH,
                    (card->face / ATLAS_PER_ROW) * ATLAS_CELL_HEIGHT,
                    ATLAS_CELL_WIDTH, ATLAS_CELL_HEIGHT };
  render_mesh(cmd, r, r->card_face, &object);

  object.model = multiply(base, multiply(translation_m4x4({ 0, -half, 0 }), rotation_z_m4x4(PI)));
  object.material = MATERIAL_CARD_BACK;
  object.region = {};
  render_mesh(cmd, r, r->card_face, &object);

  object.model = multiply(base, scale_m4x4({ 1, card->thickness, 1 }));
  object.material = MATERIAL_FLAT;
  object.color = card->highlight ? render_color(golf_yellow) : Vector4{ 0.55f, 0.55f, 0.52f, 1 };
  object.region.x = card->highlight ? 1.0f : 0.0f; // unlit
  render_mesh(cmd, r, r->card_side, &object);

  // a yellow rim on the table around anything that can be acted on
  if (card->highlight) {
    Vector3 position = { card->position.x, 0.006f, card->position.z };
    Vector3 scale = { 1.0f + 0.18f / CARD_WIDTH, 1, 1.0f + 0.18f / CARD_HEIGHT };
    object.model = multiply(translation_m4x4(position), multiply(rotation_y_m4x4(card->yaw), scale_m4x4(scale)));
    render_mesh(cmd, r, r->card_face, &object);
  }
}

// records the scene into the frame started by vk_begin_frame()
internal void
render_table(Vk_Context *vk, Renderer *r, const Table_Layout *layout, const Table_Camera *camera) {
  VkCommandBuffer cmd = vk->frames[vk->frame_index].command_buffer;

  Scene_Uniforms uniforms = {};
  uniforms.view_projection = camera->view_projection;
  Vector3 light = normalized(Vector3{ -0.35f, 1.0f, 0.25f });
  uniforms.light_direction = { light.x, light.y, light.z, 0 };
  uniforms.table = { layout->table_radius, 0, 0, 0 };
  SDL_memcpy(r->uniforms[vk->frame_index].mapped, &uniforms, sizeof(uniforms));

  VkDeviceSize offset = 0;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline_layout, 0, 1, &r->sets[vk->frame_index], 0, NULL);
  vkCmdBindVertexBuffers(cmd, 0, 1, &r->vertex_buffer.buffer, &offset);

  Object_Constants object = {};
  object.model = scale_m4x4({ layout->table_radius, 1, layout->table_radius });
  object.material = MATERIAL_WOOD;
  render_mesh(cmd, r, r->table_top, &object);

  object.material = MATERIAL_FLAT;
  object.color = { 0.30f, 0.19f, 0.10f, 1 };
  render_mesh(cmd, r, r->table_rim, &object);

  for (u32 i = 0; i < layout->count; i++) {
    if (!layout->cards[i].hidden)
      render_card(cmd, r, &layout->cards[i]);
  }
}
