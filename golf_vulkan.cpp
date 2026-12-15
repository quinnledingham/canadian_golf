internal bool8
vk_check(VkResult result, const char *call) {
  if (result == VK_SUCCESS)
    return true;

  vk_log_error("%s failed (VkResult %d)\n", call, result);
  return false;
}

#ifdef DEBUG

internal VKAPI_ATTR VkBool32 VKAPI_CALL
vk_debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                  VkDebugUtilsMessageTypeFlagsEXT type,
                  const VkDebugUtilsMessengerCallbackDataEXT *data,
                  void *user_data) {
  (void)severity;
  (void)type;

  Vk_Context *vk = (Vk_Context *)user_data;
  vk->validation_messages++;
  vk_log_error("%s\n", data->pMessage);

  return VK_FALSE;
}

internal bool8
vk_has_layer(Arena *scratch, const char *name) {
  Arena_Temp temp = arena_temp_begin(scratch);

  u32 count = 0;
  vkEnumerateInstanceLayerProperties(&count, NULL);
  VkLayerProperties *layers = ARENA_PUSH_ARRAY(scratch, VkLayerProperties, count);
  vkEnumerateInstanceLayerProperties(&count, layers);

  bool8 found = false;
  for (u32 i = 0; i < count; i++) {
    if (SDL_strcmp(layers[i].layerName, name) == 0)
      found = true;
  }

  arena_temp_end(temp);
  return found;
}

#endif // DEBUG

internal bool8
vk_create_instance(Vk_Context *vk) {
  Arena_Temp temp = arena_temp_begin(vk->scratch);

  u32 sdl_count = 0;
  const char *const *sdl_extensions = SDL_Vulkan_GetInstanceExtensions(&sdl_count);
  if (!sdl_extensions) {
    vk_log_error("SDL_Vulkan_GetInstanceExtensions failed: %s\n", SDL_GetError());
    return false;
  }

  const char **extensions = ARENA_PUSH_ARRAY(vk->scratch, const char *, sdl_count + 1);
  u32 extension_count = 0;
  for (u32 i = 0; i < sdl_count; i++) {
    extensions[extension_count++] = sdl_extensions[i];
  }

  VkApplicationInfo app_info = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
  app_info.pApplicationName = "Canadian Golf";
  app_info.apiVersion = VK_API_VERSION_1_3;

  VkInstanceCreateInfo create_info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
  create_info.pApplicationInfo = &app_info;

#ifdef DEBUG
  const char *validation_layer = "VK_LAYER_KHRONOS_validation";
  bool8 validation = vk_has_layer(vk->scratch, validation_layer);
  if (validation) {
    create_info.enabledLayerCount = 1;
    create_info.ppEnabledLayerNames = &validation_layer;
    extensions[extension_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
  } else {
    vk_log("validation layer not installed, running without it\n");
  }
#endif // DEBUG

  create_info.enabledExtensionCount = extension_count;
  create_info.ppEnabledExtensionNames = extensions;

  bool8 ok = VK_CHECK(vkCreateInstance(&create_info, NULL, &vk->instance));
  arena_temp_end(temp);
  if (!ok)
    return false;

#define VK_LOAD_INSTANCE_FUNCTION(name) \
  name = (PFN_##name)vkGetInstanceProcAddr(vk->instance, #name); \
  if (!name) { vk_log_error("missing function %s\n", #name); return false; }

  VK_INSTANCE_FUNCTIONS(VK_LOAD_INSTANCE_FUNCTION)

#ifdef DEBUG
  if (validation) {
    VK_LOAD_INSTANCE_FUNCTION(vkCreateDebugUtilsMessengerEXT)
    VK_LOAD_INSTANCE_FUNCTION(vkDestroyDebugUtilsMessengerEXT)

    VkDebugUtilsMessengerCreateInfoEXT messenger_info = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
    messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger_info.pfnUserCallback = vk_debug_callback;
    messenger_info.pUserData = vk;

    if (!VK_CHECK(vkCreateDebugUtilsMessengerEXT(vk->instance, &messenger_info, NULL, &vk->debug_messenger)))
      return false;
    vk_log("validation enabled\n");
  }
#endif // DEBUG

  return true;
}

internal bool8
vk_device_supports(Vk_Context *vk, VkPhysicalDevice device) {
  VkPhysicalDeviceProperties properties;
  vkGetPhysicalDeviceProperties(device, &properties);
  if (properties.apiVersion < VK_API_VERSION_1_3)
    return false;

  VkPhysicalDeviceVulkan13Features features13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
  VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
  features.pNext = &features13;
  vkGetPhysicalDeviceFeatures2(device, &features);
  if (!features13.dynamicRendering || !features13.synchronization2)
    return false;

  Arena_Temp temp = arena_temp_begin(vk->scratch);

  u32 count = 0;
  vkEnumerateDeviceExtensionProperties(device, NULL, &count, NULL);
  VkExtensionProperties *extensions = ARENA_PUSH_ARRAY(vk->scratch, VkExtensionProperties, count);
  vkEnumerateDeviceExtensionProperties(device, NULL, &count, extensions);

  bool8 has_swapchain = false;
  for (u32 i = 0; i < count; i++) {
    if (SDL_strcmp(extensions[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
      has_swapchain = true;
  }

  arena_temp_end(temp);
  return has_swapchain;
}

// a queue family that can both draw and present, or -1
internal s32
vk_find_queue_family(Vk_Context *vk, VkPhysicalDevice device) {
  Arena_Temp temp = arena_temp_begin(vk->scratch);

  u32 count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(device, &count, NULL);
  VkQueueFamilyProperties *families = ARENA_PUSH_ARRAY(vk->scratch, VkQueueFamilyProperties, count);
  vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families);

  s32 result = -1;
  for (u32 i = 0; i < count && result < 0; i++) {
    VkBool32 present = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(device, i, vk->surface, &present);
    if (present && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
      result = (s32)i;
  }

  arena_temp_end(temp);
  return result;
}

internal bool8
vk_pick_physical_device(Vk_Context *vk) {
  Arena_Temp temp = arena_temp_begin(vk->scratch);

  u32 count = 0;
  vkEnumeratePhysicalDevices(vk->instance, &count, NULL);
  VkPhysicalDevice *devices = ARENA_PUSH_ARRAY(vk->scratch, VkPhysicalDevice, count);
  vkEnumeratePhysicalDevices(vk->instance, &count, devices);

  // first suitable device, unless a later one is discrete and the current pick is not
  bool8 picked_discrete = false;
  for (u32 i = 0; i < count; i++) {
    if (!vk_device_supports(vk, devices[i]))
      continue;

    s32 family = vk_find_queue_family(vk, devices[i]);
    if (family < 0)
      continue;

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(devices[i], &properties);
    bool8 discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;

    if (!vk->physical_device || (discrete && !picked_discrete)) {
      vk->physical_device = devices[i];
      vk->queue_family = (u32)family;
      picked_discrete = discrete;
    }
  }

  arena_temp_end(temp);

  if (!vk->physical_device) {
    vk_log_error("no GPU supports Vulkan 1.3 and can present to the window\n");
    return false;
  }

  VkPhysicalDeviceProperties properties;
  vkGetPhysicalDeviceProperties(vk->physical_device, &properties);
  vk_log("using %s\n", properties.deviceName);

  return true;
}

internal bool8
vk_create_device(Vk_Context *vk) {
  float32 priority = 1.0f;
  VkDeviceQueueCreateInfo queue_info = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
  queue_info.queueFamilyIndex = vk->queue_family;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;

  VkPhysicalDeviceVulkan13Features features13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
  features13.dynamicRendering = VK_TRUE;
  features13.synchronization2 = VK_TRUE;

  const char *extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;

  VkPhysicalDeviceFeatures2 supported = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
  vkGetPhysicalDeviceFeatures2(vk->physical_device, &supported);

  VkPhysicalDeviceFeatures enabled = {};
  enabled.samplerAnisotropy = supported.features.samplerAnisotropy;
  if (enabled.samplerAnisotropy) {
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(vk->physical_device, &properties);
    vk->max_anisotropy = SDL_min(properties.limits.maxSamplerAnisotropy, 8.0f);
  }

  VkDeviceCreateInfo create_info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
  create_info.pEnabledFeatures = &enabled;
  create_info.pNext = &features13;
  create_info.queueCreateInfoCount = 1;
  create_info.pQueueCreateInfos = &queue_info;
  create_info.enabledExtensionCount = 1;
  create_info.ppEnabledExtensionNames = &extension;

  if (!VK_CHECK(vkCreateDevice(vk->physical_device, &create_info, NULL, &vk->device)))
    return false;

#define VK_LOAD_DEVICE_FUNCTION(name) \
  name = (PFN_##name)vkGetDeviceProcAddr(vk->device, #name); \
  if (!name) { vk_log_error("missing function %s\n", #name); return false; }

  VK_DEVICE_FUNCTIONS(VK_LOAD_DEVICE_FUNCTION)

  vkGetDeviceQueue(vk->device, vk->queue_family, 0, &vk->queue);

  return true;
}

// UNORM, so colours given in hex reach the screen unchanged
internal bool8
vk_pick_surface_format(Vk_Context *vk) {
  Arena_Temp temp = arena_temp_begin(vk->scratch);

  u32 count = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, vk->surface, &count, NULL);
  VkSurfaceFormatKHR *formats = ARENA_PUSH_ARRAY(vk->scratch, VkSurfaceFormatKHR, count);
  vkGetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, vk->surface, &count, formats);

  bool8 found = count > 0;
  if (found) {
    vk->surface_format = formats[0];
    for (u32 i = 0; i < count; i++) {
      if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        vk->surface_format = formats[i];
    }
  } else {
    vk_log_error("the surface has no formats\n");
  }

  arena_temp_end(temp);
  return found;
}

internal void
vk_destroy_swapchain_images(Vk_Context *vk) {
  for (u32 i = 0; i < vk->image_count; i++) {
    vkDestroyImageView(vk->device, vk->images[i].view, NULL);
    vkDestroySemaphore(vk->device, vk->images[i].render_finished, NULL);
    vk->images[i] = {};
  }
  vk->image_count = 0;
}

//
// Buffers and images, each with its own allocation. There are only a handful.
//

internal bool8
vk_allocate(Vk_Context *vk, VkMemoryRequirements requirements, VkMemoryPropertyFlags wanted, VkDeviceMemory *memory) {
  VkPhysicalDeviceMemoryProperties properties;
  vkGetPhysicalDeviceMemoryProperties(vk->physical_device, &properties);

  for (u32 i = 0; i < properties.memoryTypeCount; i++) {
    if ((requirements.memoryTypeBits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & wanted) == wanted) {
      VkMemoryAllocateInfo info = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
      info.allocationSize = requirements.size;
      info.memoryTypeIndex = i;
      return VK_CHECK(vkAllocateMemory(vk->device, &info, NULL, memory));
    }
  }

  vk_log_error("no suitable memory type\n");
  return false;
}

// host visible buffers come back mapped
internal bool8
vk_create_buffer(Vk_Context *vk, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, Vk_Buffer *out) {
  VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
  info.size = size;
  info.usage = usage;
  if (!VK_CHECK(vkCreateBuffer(vk->device, &info, NULL, &out->buffer)))
    return false;

  VkMemoryRequirements requirements;
  vkGetBufferMemoryRequirements(vk->device, out->buffer, &requirements);
  if (!vk_allocate(vk, requirements, properties, &out->memory))
    return false;
  if (!VK_CHECK(vkBindBufferMemory(vk->device, out->buffer, out->memory, 0)))
    return false;

  if (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
    return VK_CHECK(vkMapMemory(vk->device, out->memory, 0, size, 0, &out->mapped));
  return true;
}

internal void
vk_destroy_buffer(Vk_Context *vk, Vk_Buffer *buffer) {
  vkDestroyBuffer(vk->device, buffer->buffer, NULL);
  vkFreeMemory(vk->device, buffer->memory, NULL);
  *buffer = {};
}

internal bool8
vk_create_image(Vk_Context *vk, u32 width, u32 height, u32 mip_levels, VkSampleCountFlagBits samples,
                VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, Vk_Image *out) {
  VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = { width, height, 1 };
  info.mipLevels = mip_levels;
  info.arrayLayers = 1;
  info.samples = samples;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  if (!VK_CHECK(vkCreateImage(vk->device, &info, NULL, &out->image)))
    return false;

  VkMemoryRequirements requirements;
  vkGetImageMemoryRequirements(vk->device, out->image, &requirements);
  if (!vk_allocate(vk, requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &out->memory))
    return false;
  if (!VK_CHECK(vkBindImageMemory(vk->device, out->image, out->memory, 0)))
    return false;

  VkImageViewCreateInfo view_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
  view_info.image = out->image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = format;
  view_info.subresourceRange = { aspect, 0, mip_levels, 0, 1 };
  return VK_CHECK(vkCreateImageView(vk->device, &view_info, NULL, &out->view));
}

internal void
vk_destroy_image(Vk_Context *vk, Vk_Image *image) {
  vkDestroyImageView(vk->device, image->view, NULL);
  vkDestroyImage(vk->device, image->image, NULL);
  vkFreeMemory(vk->device, image->memory, NULL);
  *image = {};
}

// Leaves the extent at 0 when the window is minimized.
internal bool8
vk_create_swapchain(Vk_Context *vk) {
  VkSurfaceCapabilitiesKHR capabilities;
  if (!VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->physical_device, vk->surface, &capabilities)))
    return false;

  VkExtent2D extent = capabilities.currentExtent;
  if (extent.width == UINT32_MAX) { // the swapchain decides the size of the surface
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(vk->window, &width, &height);
    extent.width  = SDL_clamp((u32)width,  capabilities.minImageExtent.width,  capabilities.maxImageExtent.width);
    extent.height = SDL_clamp((u32)height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
  }

  if (extent.width == 0 || extent.height == 0) {
    vk->extent = {};
    return true;
  }

  if (!VK_CHECK(vkDeviceWaitIdle(vk->device)))
    return false;

  u32 min_images = capabilities.minImageCount + 1;
  if (capabilities.maxImageCount > 0 && min_images > capabilities.maxImageCount)
    min_images = capabilities.maxImageCount;

  VkSwapchainKHR old_swapchain = vk->swapchain;

  VkSwapchainCreateInfoKHR create_info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
  create_info.surface = vk->surface;
  create_info.minImageCount = min_images;
  create_info.imageFormat = vk->surface_format.format;
  create_info.imageColorSpace = vk->surface_format.colorSpace;
  create_info.imageExtent = extent;
  create_info.imageArrayLayers = 1;
  create_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  vk->can_capture = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
  if (vk->can_capture)
    create_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  create_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  create_info.preTransform = capabilities.currentTransform;
  create_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  create_info.presentMode = VK_PRESENT_MODE_FIFO_KHR; // vsync, always available
  create_info.clipped = VK_TRUE;
  create_info.oldSwapchain = old_swapchain;

  VkSwapchainKHR swapchain;
  if (!VK_CHECK(vkCreateSwapchainKHR(vk->device, &create_info, NULL, &swapchain)))
    return false;

  vk_destroy_swapchain_images(vk);
  if (old_swapchain)
    vkDestroySwapchainKHR(vk->device, old_swapchain, NULL);

  vk->swapchain = swapchain;
  vk->extent = extent;
  vk->swapchain_dirty = false;

  u32 count = 0;
  vkGetSwapchainImagesKHR(vk->device, swapchain, &count, NULL);
  if (count > VK_MAX_SWAPCHAIN_IMAGES) {
    vk_log_error("swapchain has %u images, the limit is %d\n", count, VK_MAX_SWAPCHAIN_IMAGES);
    return false;
  }
  VkImage images[VK_MAX_SWAPCHAIN_IMAGES];
  if (!VK_CHECK(vkGetSwapchainImagesKHR(vk->device, swapchain, &count, images)))
    return false;

  vk->image_count = count;
  for (u32 i = 0; i < count; i++) {
    Vk_Swapchain_Image *image = &vk->images[i];
    image->image = images[i];

    VkImageViewCreateInfo view_info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    view_info.image = images[i];
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = vk->surface_format.format;
    view_info.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (!VK_CHECK(vkCreateImageView(vk->device, &view_info, NULL, &image->view)))
      return false;

    VkSemaphoreCreateInfo semaphore_info = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    if (!VK_CHECK(vkCreateSemaphore(vk->device, &semaphore_info, NULL, &image->render_finished)))
      return false;
  }

  vk_destroy_image(vk, &vk->color_target);
  vk_destroy_image(vk, &vk->depth_target);
  return vk_create_image(vk, extent.width, extent.height, 1, VK_SAMPLES, vk->surface_format.format,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, &vk->color_target)
      && vk_create_image(vk, extent.width, extent.height, 1, VK_SAMPLES, VK_DEPTH_FORMAT,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &vk->depth_target);
}

internal bool8
vk_create_frames(Vk_Context *vk) {
  for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
    Vk_Frame *frame = &vk->frames[i];

    VkCommandPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = vk->queue_family;
    if (!VK_CHECK(vkCreateCommandPool(vk->device, &pool_info, NULL, &frame->command_pool)))
      return false;

    VkCommandBufferAllocateInfo buffer_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    buffer_info.commandPool = frame->command_pool;
    buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffer_info.commandBufferCount = 1;
    if (!VK_CHECK(vkAllocateCommandBuffers(vk->device, &buffer_info, &frame->command_buffer)))
      return false;

    VkSemaphoreCreateInfo semaphore_info = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    if (!VK_CHECK(vkCreateSemaphore(vk->device, &semaphore_info, NULL, &frame->image_acquired)))
      return false;

    VkFenceCreateInfo fence_info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (!VK_CHECK(vkCreateFence(vk->device, &fence_info, NULL, &frame->in_flight)))
      return false;
  }

  return true;
}

internal bool8
vk_init(Vk_Context *vk, SDL_Window *window, Arena *scratch) {
  vk->window = window;
  vk->scratch = scratch;

  vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
  if (!vkGetInstanceProcAddr) {
    vk_log_error("no Vulkan loader: %s\n", SDL_GetError());
    return false;
  }

#define VK_LOAD_GLOBAL_FUNCTION(name) \
  name = (PFN_##name)vkGetInstanceProcAddr(NULL, #name); \
  if (!name) { vk_log_error("missing function %s\n", #name); return false; }

  VK_GLOBAL_FUNCTIONS(VK_LOAD_GLOBAL_FUNCTION)

  if (!vk_create_instance(vk))
    return false;

  if (!SDL_Vulkan_CreateSurface(window, vk->instance, NULL, &vk->surface)) {
    vk_log_error("SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
    return false;
  }

  return vk_pick_physical_device(vk)
      && vk_create_device(vk)
      && vk_pick_surface_format(vk)
      && vk_create_swapchain(vk)
      && vk_create_frames(vk);
}

internal void
vk_image_barrier(VkCommandBuffer cmd, VkImage image,
                 VkImageLayout old_layout, VkImageLayout new_layout,
                 VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                 VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access,
                 VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, u32 mip = 0, u32 mip_count = 1) {
  VkImageMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
  barrier.srcStageMask = src_stage;
  barrier.srcAccessMask = src_access;
  barrier.dstStageMask = dst_stage;
  barrier.dstAccessMask = dst_access;
  barrier.oldLayout = old_layout;
  barrier.newLayout = new_layout;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = { aspect, mip, mip_count, 0, 1 };

  VkDependencyInfo dependency = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
  dependency.imageMemoryBarrierCount = 1;
  dependency.pImageMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
}

internal Vk_Frame_Result
vk_begin_frame(Vk_Context *vk, Color_RGBA clear_color) {
  int width = 0, height = 0;
  SDL_GetWindowSizeInPixels(vk->window, &width, &height);
  if (SDL_GetWindowFlags(vk->window) & SDL_WINDOW_MINIMIZED)
    return VK_FRAME_MINIMIZED;

  if (vk->swapchain_dirty || (u32)width != vk->extent.width || (u32)height != vk->extent.height) {
    if (!vk_create_swapchain(vk))
      return VK_FRAME_FAILED;
  }
  if (vk->extent.width == 0)
    return VK_FRAME_MINIMIZED;

  Vk_Frame *frame = &vk->frames[vk->frame_index];
  if (!VK_CHECK(vkWaitForFences(vk->device, 1, &frame->in_flight, VK_TRUE, UINT64_MAX)))
    return VK_FRAME_FAILED;

  VkResult result = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX, frame->image_acquired, VK_NULL_HANDLE, &vk->image_index);
  if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    vk->swapchain_dirty = true;
    return VK_FRAME_RETRY;
  }
  if (result != VK_SUBOPTIMAL_KHR && !vk_check(result, "vkAcquireNextImageKHR"))
    return VK_FRAME_FAILED;

  Vk_Swapchain_Image *image = &vk->images[vk->image_index];

  vkResetFences(vk->device, 1, &frame->in_flight);
  vkResetCommandPool(vk->device, frame->command_pool, 0);

  VkCommandBuffer cmd = frame->command_buffer;
  VkCommandBufferBeginInfo begin_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (!VK_CHECK(vkBeginCommandBuffer(cmd, &begin_info)))
    return VK_FRAME_FAILED;

  // the source stage matches the acquire semaphore wait in vk_end_frame()
  vk_image_barrier(cmd, image->image,
                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

  // the targets are shared by the frames in flight, so wait for the last frame's writes
  vk_image_barrier(cmd, vk->color_target.image,
                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
  VkPipelineStageFlags2 depth_stages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
  vk_image_barrier(cmd, vk->depth_target.image,
                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
                   depth_stages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   depth_stages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   VK_IMAGE_ASPECT_DEPTH_BIT);

  Vector4 clear = cv4(clear_color);
  VkRenderingAttachmentInfo color_attachment = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
  color_attachment.imageView = vk->color_target.view;
  color_attachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
  color_attachment.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
  color_attachment.resolveImageView = image->view;
  color_attachment.resolveImageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
  color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color_attachment.clearValue.color = { { clear.r / 255.0f, clear.g / 255.0f, clear.b / 255.0f, clear.a / 255.0f } };

  VkRenderingAttachmentInfo depth_attachment = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
  depth_attachment.imageView = vk->depth_target.view;
  depth_attachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
  depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  depth_attachment.clearValue.depthStencil = { 1.0f, 0 };

  VkRenderingInfo rendering_info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
  rendering_info.renderArea.extent = vk->extent;
  rendering_info.layerCount = 1;
  rendering_info.colorAttachmentCount = 1;
  rendering_info.pColorAttachments = &color_attachment;
  rendering_info.pDepthAttachment = &depth_attachment;

  vkCmdBeginRendering(cmd, &rendering_info);

  VkViewport viewport = { 0, 0, (float32)vk->extent.width, (float32)vk->extent.height, 0, 1 };
  VkRect2D scissor = { { 0, 0 }, vk->extent };
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);

  return VK_FRAME_PRESENTED;
}

// Submits and presents what was recorded since vk_begin_frame().
// With a capture buffer, the picture is also copied into it.
internal Vk_Frame_Result
vk_end_frame(Vk_Context *vk, Vk_Buffer *capture) {
  Vk_Frame *frame = &vk->frames[vk->frame_index];
  Vk_Swapchain_Image *image = &vk->images[vk->image_index];
  VkCommandBuffer cmd = frame->command_buffer;

  vkCmdEndRendering(cmd);

  VkImageLayout layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
  if (capture) {
    vk_image_barrier(cmd, image->image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    VkBufferImageCopy region = {};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { vk->extent.width, vk->extent.height, 1 };
    vkCmdCopyImageToBuffer(cmd, image->image, layout, capture->buffer, 1, &region);
  }

  vk_image_barrier(cmd, image->image, layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);

  if (!VK_CHECK(vkEndCommandBuffer(cmd)))
    return VK_FRAME_FAILED;

  VkSemaphoreSubmitInfo wait_info = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
  wait_info.semaphore = frame->image_acquired;
  wait_info.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

  VkSemaphoreSubmitInfo signal_info = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
  signal_info.semaphore = image->render_finished;
  signal_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

  VkCommandBufferSubmitInfo command_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
  command_info.commandBuffer = cmd;

  VkSubmitInfo2 submit_info = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
  submit_info.waitSemaphoreInfoCount = 1;
  submit_info.pWaitSemaphoreInfos = &wait_info;
  submit_info.commandBufferInfoCount = 1;
  submit_info.pCommandBufferInfos = &command_info;
  submit_info.signalSemaphoreInfoCount = 1;
  submit_info.pSignalSemaphoreInfos = &signal_info;

  if (!VK_CHECK(vkQueueSubmit2(vk->queue, 1, &submit_info, frame->in_flight)))
    return VK_FRAME_FAILED;

  VkPresentInfoKHR present_info = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
  present_info.waitSemaphoreCount = 1;
  present_info.pWaitSemaphores = &image->render_finished;
  present_info.swapchainCount = 1;
  present_info.pSwapchains = &vk->swapchain;
  present_info.pImageIndices = &vk->image_index;

  vk->frame_index = (vk->frame_index + 1) % VK_FRAMES_IN_FLIGHT;

  VkResult result = vkQueuePresentKHR(vk->queue, &present_info);
  if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
    vk->swapchain_dirty = true;
    return VK_FRAME_RETRY;
  }
  if (!vk_check(result, "vkQueuePresentKHR"))
    return VK_FRAME_FAILED;

  return VK_FRAME_PRESENTED;
}

// Safe to call after a partial vk_init().
internal void
vk_shutdown(Vk_Context *vk) {
  if (vk->device && vkDeviceWaitIdle) {
    vkDeviceWaitIdle(vk->device);

    for (u32 i = 0; i < VK_FRAMES_IN_FLIGHT; i++) {
      vkDestroyFence(vk->device, vk->frames[i].in_flight, NULL);
      vkDestroySemaphore(vk->device, vk->frames[i].image_acquired, NULL);
      vkDestroyCommandPool(vk->device, vk->frames[i].command_pool, NULL);
    }

    vk_destroy_image(vk, &vk->color_target);
    vk_destroy_image(vk, &vk->depth_target);
    vk_destroy_swapchain_images(vk);
    vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
    vkDestroyDevice(vk->device, NULL);
  }

  if (vk->instance) {
    SDL_Vulkan_DestroySurface(vk->instance, vk->surface, NULL);

#ifdef DEBUG
    if (vk->debug_messenger)
      vkDestroyDebugUtilsMessengerEXT(vk->instance, vk->debug_messenger, NULL);
    vk_log("%u validation messages\n", vk->validation_messages);
#endif // DEBUG

    vkDestroyInstance(vk->instance, NULL);
  }
}
