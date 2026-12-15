//
// CUI on Vulkan: its memory, a renderer for its draw data, and the golf theme and fonts.
// CUI itself (libs/cui-1.5.0/cui.c) is compiled once, as C, by build.bat.
//

#define UI_HEAP_SIZE     MEGABYTES(24)
#define UI_MAX_TEXTURES  64
#define UI_MAX_VERTICES  32768
#define UI_MAX_INDICES   98304

#include "ui.vert.h" // SPIR-V built from assets/shaders by build.bat
#include "ui.frag.h"

//
// CUI's heap. A first-fit list in one block, so nothing reaches malloc.
//

struct Heap_Header {
  u64 size;      // of the payload, a multiple of 16
  u64 prev_size; // payload of the block before this one in memory, 0 for the first
  // the free flag lives in the low bit of size, which is always 0 otherwise
};
static_assert(sizeof(Heap_Header) == 16, "payloads must stay 16 byte aligned");

struct Ui_Heap {
  u8 *base;
  u64 size;
  u64 used;
  u64 peak;
};

#define HEAP_FREE 1ull

inline u64 heap_block_size(const Heap_Header *block) { return block->size & ~HEAP_FREE; }
inline bool8 heap_block_free(const Heap_Header *block) { return (block->size & HEAP_FREE) != 0; }

internal Heap_Header*
heap_next(Ui_Heap *heap, Heap_Header *block) {
  u8 *next = (u8 *)(block + 1) + heap_block_size(block);
  return next < heap->base + heap->size ? (Heap_Header *)next : NULL;
}

internal void
heap_init(Ui_Heap *heap, u8 *base, u64 size) {
  heap->base = base;
  heap->size = size & ~15ull;
  Heap_Header *first = (Heap_Header *)heap->base;
  first->size = (heap->size - sizeof(Heap_Header)) | HEAP_FREE;
  first->prev_size = 0;
}

internal void*
heap_alloc(size_t wanted, void *user) {
  Ui_Heap *heap = (Ui_Heap *)user;
  u64 size = ((u64)SDL_max(wanted, (size_t)16) + 15) & ~15ull;

  for (Heap_Header *block = (Heap_Header *)heap->base; block; block = heap_next(heap, block)) {
    u64 have = heap_block_size(block);
    if (!heap_block_free(block) || have < size)
      continue;

    // split off the rest if it can hold a block of its own
    if (have >= size + sizeof(Heap_Header) + 16) {
      Heap_Header *rest = (Heap_Header *)((u8 *)(block + 1) + size);
      rest->size = (have - size - sizeof(Heap_Header)) | HEAP_FREE;
      rest->prev_size = size;
      Heap_Header *after = heap_next(heap, rest);
      if (after)
        after->prev_size = heap_block_size(rest);
      have = size;
    }

    block->size = have;
    heap->used += have;
    heap->peak = SDL_max(heap->peak, heap->used);
    return block + 1;
  }

  app_log_error("CUI's heap is full (%llu of %llu bytes used, %zu requested)\n", heap->used, heap->size, wanted);
  return NULL;
}

internal void
heap_release(void *pointer, void *user) {
  if (!pointer)
    return;
  Ui_Heap *heap = (Ui_Heap *)user;
  Heap_Header *block = (Heap_Header *)pointer - 1;
  heap->used -= heap_block_size(block);
  block->size |= HEAP_FREE;

  Heap_Header *next = heap_next(heap, block);
  if (next && heap_block_free(next)) {
    block->size = (heap_block_size(block) + sizeof(Heap_Header) + heap_block_size(next)) | HEAP_FREE;
    next = heap_next(heap, block);
    if (next)
      next->prev_size = heap_block_size(block);
  }

  if (block->prev_size) {
    Heap_Header *previous = (Heap_Header *)((u8 *)block - sizeof(Heap_Header) - block->prev_size);
    if (heap_block_free(previous)) {
      previous->size = (heap_block_size(previous) + sizeof(Heap_Header) + heap_block_size(block)) | HEAP_FREE;
      next = heap_next(heap, previous);
      if (next)
        next->prev_size = heap_block_size(previous);
    }
  }
}

internal void*
heap_resize(void *pointer, size_t wanted, void *user) {
  if (!pointer)
    return heap_alloc(wanted, user);
  if (wanted == 0) {
    heap_release(pointer, user);
    return NULL;
  }

  Heap_Header *block = (Heap_Header *)pointer - 1;
  u64 have = heap_block_size(block);
  if (wanted <= have)
    return pointer;

  void *bigger = heap_alloc(wanted, user);
  if (bigger) {
    SDL_memcpy(bigger, pointer, (size_t)have);
    heap_release(pointer, user);
  }
  return bigger;
}

//
// The renderer
//

struct Ui_Texture {
  Vk_Image image;
  VkDescriptorSet set;
  u32 width, height;
  u32 bytes_per_pixel;
  bool8 used;
};

struct Ui_Renderer {
  cui_ctx *ctx;
  Ui_Heap heap;
  bool8 overflowed; // logged once

  Vk_Buffer vertices[VK_FRAMES_IN_FLIGHT];
  Vk_Buffer indices[VK_FRAMES_IN_FLIGHT];

  Ui_Texture textures[UI_MAX_TEXTURES];
  VkSampler sampler;
  VkDescriptorSetLayout set_layout;
  VkDescriptorPool descriptor_pool;
  VkPipelineLayout pipeline_layout;
  VkPipeline pipeline;

  // texture uploads wait for the GPU on their own, apart from the frames
  VkCommandPool upload_pool;
  VkCommandBuffer upload_cmd;
  VkFence upload_fence;

  cui_font display_font; // Limelight
  cui_font body_font;    // Chela One

  cui_texture xbox_glyphs; // 500 x 400, 5 by 4 glyphs
};

// CUI hands out its textures as numbers, here the slot plus one
internal Ui_Texture*
ui_texture_of(Ui_Renderer *r, cui_texture handle) {
  if (handle == 0 || handle > UI_MAX_TEXTURES)
    return NULL;
  Ui_Texture *texture = &r->textures[handle - 1];
  return texture->used ? texture : NULL;
}

// Copies pixels into a rectangle of the texture and waits for it to land.
// With no pixels the rectangle becomes transparent.
internal bool8
ui_upload(Vk_Context *vk, Ui_Renderer *r, Ui_Texture *texture, bool8 first,
          u32 x, u32 y, u32 width, u32 height, const void *pixels, u32 stride) {
  u32 row_size = width * texture->bytes_per_pixel;

  Vk_Buffer staging = {};
  if (!vk_create_buffer(vk, (u64)row_size * height, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &staging))
    return false;

  for (u32 row = 0; row < height; row++) {
    u8 *to = (u8 *)staging.mapped + (u64)row * row_size;
    if (pixels)
      SDL_memcpy(to, (const u8 *)pixels + (u64)row * stride, row_size);
    else
      SDL_memset(to, 0, row_size);
  }

  VkImage image = texture->image.image;
  vkResetCommandPool(vk->device, r->upload_pool, 0);
  VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  bool8 ok = VK_CHECK(vkBeginCommandBuffer(r->upload_cmd, &begin));

  if (ok) {
    // frames already submitted may still be reading the texture
    vk_image_barrier(r->upload_cmd, image,
                     first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     first ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     first ? VK_ACCESS_2_NONE : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkBufferImageCopy region = {};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageOffset = { (s32)x, (s32)y, 0 };
    region.imageExtent = { width, height, 1 };
    vkCmdCopyBufferToImage(r->upload_cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    vk_image_barrier(r->upload_cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    ok = VK_CHECK(vkEndCommandBuffer(r->upload_cmd));
  }

  if (ok) {
    VkCommandBufferSubmitInfo command_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
    command_info.commandBuffer = r->upload_cmd;
    VkSubmitInfo2 submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command_info;
    ok = VK_CHECK(vkQueueSubmit2(vk->queue, 1, &submit, r->upload_fence))
      && VK_CHECK(vkWaitForFences(vk->device, 1, &r->upload_fence, VK_TRUE, UINT64_MAX))
      && VK_CHECK(vkResetFences(vk->device, 1, &r->upload_fence));
  }

  vk_destroy_buffer(vk, &staging);
  return ok;
}

internal cui_texture
ui_texture_create(void *user, int width, int height, cui_texture_format format, const void *pixels) {
  Ui_Renderer *r = (Ui_Renderer *)user;
  Vk_Context *vk = &vk_ctx;

  u32 slot = 0;
  while (slot < UI_MAX_TEXTURES && r->textures[slot].used)
    slot++;
  if (slot == UI_MAX_TEXTURES || width <= 0 || height <= 0) {
    app_log_error("ui_texture_create(): out of texture slots\n");
    return 0;
  }

  Ui_Texture *texture = &r->textures[slot];
  *texture = {};
  texture->width = (u32)width;
  texture->height = (u32)height;
  texture->bytes_per_pixel = format == CUI_TEXTURE_R8 ? 1 : 4;

  VkFormat vk_format = format == CUI_TEXTURE_R8 ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
  if (!vk_create_image(vk, (u32)width, (u32)height, 1, VK_SAMPLE_COUNT_1_BIT, vk_format,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &texture->image)) {
    vk_destroy_image(vk, &texture->image);
    return 0;
  }

  VkDescriptorSetAllocateInfo allocate = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
  allocate.descriptorPool = r->descriptor_pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &r->set_layout;
  if (!VK_CHECK(vkAllocateDescriptorSets(vk->device, &allocate, &texture->set))) {
    vk_destroy_image(vk, &texture->image);
    return 0;
  }

  VkDescriptorImageInfo info = { r->sampler, texture->image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
  VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
  write.dstSet = texture->set;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &info;
  vkUpdateDescriptorSets(vk->device, 1, &write, 0, NULL);

  texture->used = true;
  if (!ui_upload(vk, r, texture, true, 0, 0, (u32)width, (u32)height, pixels, (u32)width * texture->bytes_per_pixel)) {
    texture->used = false;
    vk_destroy_image(vk, &texture->image);
    return 0;
  }
  return (cui_texture)(slot + 1);
}

internal void
ui_texture_update(void *user, cui_texture handle, int x, int y, int width, int height, const void *pixels, int stride) {
  Ui_Renderer *r = (Ui_Renderer *)user;
  Ui_Texture *texture = ui_texture_of(r, handle);
  if (!texture || width <= 0 || height <= 0 || x < 0 || y < 0)
    return;
  if ((u32)(x + width) > texture->width || (u32)(y + height) > texture->height)
    return;
  ui_upload(&vk_ctx, r, texture, false, (u32)x, (u32)y, (u32)width, (u32)height, pixels, (u32)stride);
}

internal void
ui_texture_destroy(void *user, cui_texture handle) {
  Ui_Renderer *r = (Ui_Renderer *)user;
  Ui_Texture *texture = ui_texture_of(r, handle);
  if (!texture)
    return;
  // a frame in flight may still draw with it
  vkQueueWaitIdle(vk_ctx.queue);
  vk_destroy_image(&vk_ctx, &texture->image);
  vkFreeDescriptorSets(vk_ctx.device, r->descriptor_pool, 1, &texture->set);
  *texture = {};
}

internal bool8
ui_create_pipeline(Vk_Context *vk, Ui_Renderer *r) {
  VkSamplerCreateInfo sampler_info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (!VK_CHECK(vkCreateSampler(vk->device, &sampler_info, NULL, &r->sampler)))
    return false;

  VkDescriptorSetLayoutBinding binding = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
  VkDescriptorSetLayoutCreateInfo layout_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
  layout_info.bindingCount = 1;
  layout_info.pBindings = &binding;
  if (!VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &layout_info, NULL, &r->set_layout)))
    return false;

  VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, UI_MAX_TEXTURES };
  VkDescriptorPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
  pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  pool_info.maxSets = UI_MAX_TEXTURES;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  if (!VK_CHECK(vkCreateDescriptorPool(vk->device, &pool_info, NULL, &r->descriptor_pool)))
    return false;

  VkPushConstantRange push = { VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vector2) };
  VkPipelineLayoutCreateInfo pipeline_layout_info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &r->set_layout;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (!VK_CHECK(vkCreatePipelineLayout(vk->device, &pipeline_layout_info, NULL, &r->pipeline_layout)))
    return false;

  VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
  bool8 ok = render_create_shader(vk, ui_vert_spv, sizeof(ui_vert_spv), &vertex)
          && render_create_shader(vk, ui_frag_spv, sizeof(ui_frag_spv), &fragment);

  VkPipelineShaderStageCreateInfo stages[2] = {};
  stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", NULL };
  stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", NULL };

  VkVertexInputBindingDescription vertex_binding = { 0, sizeof(cui_vertex), VK_VERTEX_INPUT_RATE_VERTEX };
  VkVertexInputAttributeDescription attributes[8] = {
    { 0, 0, VK_FORMAT_R32G32_SFLOAT,       (u32)offsetof(cui_vertex, x) },
    { 1, 0, VK_FORMAT_R32G32_SFLOAT,       (u32)offsetof(cui_vertex, u) },
    { 2, 0, VK_FORMAT_R32G32_SFLOAT,       (u32)offsetof(cui_vertex, lx) },
    { 3, 0, VK_FORMAT_R32G32_SFLOAT,       (u32)offsetof(cui_vertex, hw) },
    { 4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, (u32)offsetof(cui_vertex, r_tl) },
    { 5, 0, VK_FORMAT_R32G32_SFLOAT,       (u32)offsetof(cui_vertex, border) },
    { 6, 0, VK_FORMAT_R8G8B8A8_UNORM,      (u32)offsetof(cui_vertex, color) },
    { 7, 0, VK_FORMAT_R8G8B8A8_UNORM,      (u32)offsetof(cui_vertex, border_color) },
  };
  VkPipelineVertexInputStateCreateInfo vertex_input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
  vertex_input.vertexBindingDescriptionCount = 1;
  vertex_input.pVertexBindingDescriptions = &vertex_binding;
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

  // drawn in the 3D scene's render pass, over it, so the depth buffer is there but unused
  VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
  multisample.rasterizationSamples = VK_SAMPLES;
  VkPipelineDepthStencilStateCreateInfo depth = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };

  // CUI writes premultiplied alpha
  VkPipelineColorBlendAttachmentState blend_attachment = {};
  blend_attachment.blendEnable = VK_TRUE;
  blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
  blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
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

// the golf look: greens and yellows, over the table
internal void
ui_apply_theme(Ui_Renderer *r) {
  cui_theme *theme = cui_theme_get(r->ctx);
  cui_color *c = theme->colors;

  c[CUI_TOKEN_BACKGROUND]       = CUI_RGB(0x274D14);
  c[CUI_TOKEN_SURFACE]          = CUI_RGBA(0x005F19D9); // plates over the table
  c[CUI_TOKEN_SURFACE_RAISED]   = CUI_RGBA(0x008723E6);
  c[CUI_TOKEN_SURFACE_MUTED]    = CUI_RGBA(0x00400FCC);
  c[CUI_TOKEN_FOREGROUND]       = CUI_RGB(0xFFFBE6);
  c[CUI_TOKEN_TEXT_SECONDARY]   = CUI_RGB(0xD3E6C8);
  c[CUI_TOKEN_TEXT_MUTED]       = CUI_RGB(0xA9C99B);
  c[CUI_TOKEN_BORDER]           = CUI_RGBA(0x008723FF);
  c[CUI_TOKEN_BORDER_SUBTLE]    = CUI_RGBA(0x00872380);
  c[CUI_TOKEN_BORDER_STRONG]    = CUI_RGB(0xE7D524);
  c[CUI_TOKEN_ACCENT]           = CUI_RGB(0xE7D524);
  c[CUI_TOKEN_ACCENT_STRONG]    = CUI_RGB(0xF0E576);
  c[CUI_TOKEN_ACCENT_SUBTLE]    = CUI_RGBA(0xE7D52440);
  c[CUI_TOKEN_ACCENT_FOREGROUND] = CUI_RGB(0x1B3A0C);
  c[CUI_TOKEN_HOVER]            = CUI_RGBA(0xF0E57633);
  c[CUI_TOKEN_ACTIVE]           = CUI_RGBA(0xF0E57655);
  c[CUI_TOKEN_FOCUS_RING]       = CUI_RGB(0xF0E576);

  theme->radius_control = 8;
  theme->radius_panel = 12;
  theme->radius_surface = 14;
  theme->text_sm = 14;
  theme->text_body = 16;
  theme->text_lg = 19;
}

internal bool8
ui_load_font(Ui_Renderer *r, const char *name, cui_font *out) {
  char path[1024];
  asset_path(path, sizeof(path), name);
  *out = cui_font_load_file(r->ctx, path);
  if (*out < 0) {
    app_log_error("could not load the font %s\n", name);
    return false;
  }
  return true;
}

// The xbox glyphs are 500 x 400 in a 5 by 4 grid, indexed as in assets/atlases/xbox.txt.
#define XBOX_GLYPH_A      0
#define XBOX_GLYPH_X      2
#define XBOX_GLYPH_DPAD   4
#define XBOX_GLYPH_MENU   17
#define XBOX_COLUMNS      5
#define XBOX_ROWS         4

internal bool8
ui_init(Vk_Context *vk, Ui_Renderer *r) {
  heap_init(&r->heap, (u8 *)arena_push(&game_memory.perm, UI_HEAP_SIZE, 16), UI_HEAP_SIZE);

  for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
    if (!vk_create_buffer(vk, sizeof(cui_vertex) * UI_MAX_VERTICES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &r->vertices[i])
     || !vk_create_buffer(vk, sizeof(u32) * UI_MAX_INDICES, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &r->indices[i]))
      return false;
  }

  VkCommandPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool_info.queueFamilyIndex = vk->queue_family;
  if (!VK_CHECK(vkCreateCommandPool(vk->device, &pool_info, NULL, &r->upload_pool)))
    return false;
  VkCommandBufferAllocateInfo buffer_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
  buffer_info.commandPool = r->upload_pool;
  buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  buffer_info.commandBufferCount = 1;
  VkFenceCreateInfo fence_info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
  if (!VK_CHECK(vkAllocateCommandBuffers(vk->device, &buffer_info, &r->upload_cmd))
   || !VK_CHECK(vkCreateFence(vk->device, &fence_info, NULL, &r->upload_fence)))
    return false;

  if (!ui_create_pipeline(vk, r))
    return false;

  cui_ctx_desc desc = {};
  desc.renderer.user = r;
  desc.renderer.texture_create = ui_texture_create;
  desc.renderer.texture_update = ui_texture_update;
  desc.renderer.texture_destroy = ui_texture_destroy;
  desc.allocator.alloc = heap_alloc;
  desc.allocator.realloc = heap_resize;
  desc.allocator.free = heap_release;
  desc.allocator.user = &r->heap;
  desc.theme = CUI_THEME_DARK;
  desc.accent = CUI_ACCENT_AMBER;
  r->ctx = cui_create(&desc);
  if (!r->ctx) {
    app_log_error("cui_create failed\n");
    return false;
  }

  // Limelight for titles and Chela One for the rest. Both can be swapped for any other font.
  if (!ui_load_font(r, "fonts/Limelight-Regular.ttf", &r->display_font)
   || !ui_load_font(r, "fonts/ChelaOne-Regular.ttf", &r->body_font))
    return false;
  cui_font_set_role(r->ctx, CUI_FONT_BODY, r->body_font);
  cui_font_set_role(r->ctx, CUI_FONT_MEDIUM, r->body_font);
  cui_font_set_role(r->ctx, CUI_FONT_DISPLAY, r->display_font);
  ui_apply_theme(r);

  SDL_Surface *glyphs = load_image("atlases/xbox.png");
  if (!glyphs)
    return false;
  if (glyphs->pitch == glyphs->w * 4)
    r->xbox_glyphs = cui_image_create(r->ctx, glyphs->w, glyphs->h, glyphs->pixels);
  SDL_DestroySurface(glyphs);

  ui_ctx = r->ctx;
  return r->xbox_glyphs != 0;
}

// Safe to call after a partial ui_init(), and before vk_shutdown().
internal void
ui_shutdown(Vk_Context *vk, Ui_Renderer *r) {
  if (!vk->device || !vkDeviceWaitIdle || !vkDestroyPipeline)
    return;
  vkDeviceWaitIdle(vk->device);

  ui_ctx = NULL;
  if (r->ctx) {
#ifdef DEBUG
    app_log("CUI used at most %llu of its %llu byte heap\n", r->heap.peak, r->heap.size);
#endif // DEBUG
    cui_destroy(r->ctx);
    r->ctx = NULL;
  }

  for (u32 i = 0; i < UI_MAX_TEXTURES; i++) {
    if (r->textures[i].used)
      vk_destroy_image(vk, &r->textures[i].image);
  }
  vkDestroyPipeline(vk->device, r->pipeline, NULL);
  vkDestroyPipelineLayout(vk->device, r->pipeline_layout, NULL);
  vkDestroyDescriptorPool(vk->device, r->descriptor_pool, NULL);
  vkDestroyDescriptorSetLayout(vk->device, r->set_layout, NULL);
  vkDestroySampler(vk->device, r->sampler, NULL);
  vkDestroyFence(vk->device, r->upload_fence, NULL);
  vkDestroyCommandPool(vk->device, r->upload_pool, NULL);
  for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
    vk_destroy_buffer(vk, &r->vertices[i]);
    vk_destroy_buffer(vk, &r->indices[i]);
  }
}

// Records what CUI built this frame, over the scene.
internal void
ui_render(Vk_Context *vk, Ui_Renderer *r) {
  const cui_draw_data *data = cui_get_draw_data(r->ctx);
  if (!data || data->index_count == 0 || data->command_count == 0)
    return;

  if (data->vertex_count > UI_MAX_VERTICES || data->index_count > UI_MAX_INDICES) {
    if (!r->overflowed)
      app_log_error("the UI has too much to draw (%d vertices, %d indices)\n", data->vertex_count, data->index_count);
    r->overflowed = true;
    return;
  }

  u32 frame = vk->frame_index;
  SDL_memcpy(r->vertices[frame].mapped, data->vertices, sizeof(cui_vertex) * (u64)data->vertex_count);
  SDL_memcpy(r->indices[frame].mapped, data->indices, sizeof(u32) * (u64)data->index_count);

  VkCommandBuffer cmd = vk->frames[frame].command_buffer;
  Vector2 viewport_size = { (float32)vk->extent.width, (float32)vk->extent.height };
  VkDeviceSize offset = 0;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline);
  vkCmdBindVertexBuffers(cmd, 0, 1, &r->vertices[frame].buffer, &offset);
  vkCmdBindIndexBuffer(cmd, r->indices[frame].buffer, 0, VK_INDEX_TYPE_UINT32);
  vkCmdPushConstants(cmd, r->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(viewport_size), &viewport_size);

  s32 width = (s32)vk->extent.width, height = (s32)vk->extent.height;
  cui_texture bound = 0;
  for (s32 i = 0; i < data->command_count; i++) {
    const cui_draw_cmd *draw = &data->commands[i];
    if (draw->index_count == 0)
      continue;

    s32 x0 = SDL_clamp((s32)SDL_floorf(draw->clip.x), 0, width);
    s32 y0 = SDL_clamp((s32)SDL_floorf(draw->clip.y), 0, height);
    s32 x1 = SDL_clamp((s32)SDL_ceilf(draw->clip.x + draw->clip.w), 0, width);
    s32 y1 = SDL_clamp((s32)SDL_ceilf(draw->clip.y + draw->clip.h), 0, height);
    if (x1 <= x0 || y1 <= y0)
      continue;

    cui_texture handle = draw->texture ? draw->texture : data->font_atlas;
    Ui_Texture *texture = ui_texture_of(r, handle);
    if (!texture)
      continue;

    VkRect2D scissor = { { x0, y0 }, { (u32)(x1 - x0), (u32)(y1 - y0) } };
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    if (handle != bound) {
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->pipeline_layout, 0, 1, &texture->set, 0, NULL);
      bound = handle;
    }
    vkCmdDrawIndexed(cmd, draw->index_count, 1, draw->index_offset, 0, 0);
  }

  // the scene after this one expects the whole window
  VkRect2D whole = { { 0, 0 }, vk->extent };
  vkCmdSetScissor(cmd, 0, 1, &whole);
}
