#ifndef GOLF_VULKAN_H
#define GOLF_VULKAN_H

// Functions are loaded at runtime through SDL, so there is no vulkan-1.lib to link against.

#define VK_GLOBAL_FUNCTIONS(X) \
  X(vkCreateInstance) \
  X(vkEnumerateInstanceLayerProperties)

#define VK_INSTANCE_FUNCTIONS(X) \
  X(vkDestroyInstance) \
  X(vkEnumeratePhysicalDevices) \
  X(vkGetPhysicalDeviceProperties) \
  X(vkGetPhysicalDeviceFeatures2) \
  X(vkGetPhysicalDeviceQueueFamilyProperties) \
  X(vkGetPhysicalDeviceSurfaceSupportKHR) \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
  X(vkEnumerateDeviceExtensionProperties) \
  X(vkGetPhysicalDeviceMemoryProperties) \
  X(vkCreateDevice) \
  X(vkGetDeviceProcAddr)

#define VK_DEVICE_FUNCTIONS(X) \
  X(vkDestroyDevice) \
  X(vkDeviceWaitIdle) \
  X(vkGetDeviceQueue) \
  X(vkCreateSwapchainKHR) \
  X(vkDestroySwapchainKHR) \
  X(vkGetSwapchainImagesKHR) \
  X(vkAcquireNextImageKHR) \
  X(vkQueuePresentKHR) \
  X(vkQueueSubmit2) \
  X(vkCreateImageView) \
  X(vkDestroyImageView) \
  X(vkCreateSemaphore) \
  X(vkDestroySemaphore) \
  X(vkCreateFence) \
  X(vkDestroyFence) \
  X(vkWaitForFences) \
  X(vkResetFences) \
  X(vkCreateCommandPool) \
  X(vkDestroyCommandPool) \
  X(vkResetCommandPool) \
  X(vkAllocateCommandBuffers) \
  X(vkBeginCommandBuffer) \
  X(vkEndCommandBuffer) \
  X(vkCmdPipelineBarrier2) \
  X(vkCmdBeginRendering) \
  X(vkCmdEndRendering) \
  X(vkQueueWaitIdle) \
  X(vkCreateBuffer) \
  X(vkDestroyBuffer) \
  X(vkGetBufferMemoryRequirements) \
  X(vkBindBufferMemory) \
  X(vkAllocateMemory) \
  X(vkFreeMemory) \
  X(vkMapMemory) \
  X(vkCreateImage) \
  X(vkDestroyImage) \
  X(vkGetImageMemoryRequirements) \
  X(vkBindImageMemory) \
  X(vkCreateSampler) \
  X(vkDestroySampler) \
  X(vkCreateShaderModule) \
  X(vkDestroyShaderModule) \
  X(vkCreatePipelineLayout) \
  X(vkDestroyPipelineLayout) \
  X(vkCreateGraphicsPipelines) \
  X(vkDestroyPipeline) \
  X(vkCreateDescriptorSetLayout) \
  X(vkDestroyDescriptorSetLayout) \
  X(vkCreateDescriptorPool) \
  X(vkDestroyDescriptorPool) \
  X(vkAllocateDescriptorSets) \
  X(vkFreeDescriptorSets) \
  X(vkUpdateDescriptorSets) \
  X(vkCmdBindPipeline) \
  X(vkCmdBindDescriptorSets) \
  X(vkCmdBindVertexBuffers) \
  X(vkCmdBindIndexBuffer) \
  X(vkCmdPushConstants) \
  X(vkCmdDraw) \
  X(vkCmdDrawIndexed) \
  X(vkCmdSetViewport) \
  X(vkCmdSetScissor) \
  X(vkCmdCopyBuffer) \
  X(vkCmdCopyBufferToImage) \
  X(vkCmdCopyImageToBuffer) \
  X(vkCmdBlitImage)

#define VK_DECLARE_FUNCTION(name) global PFN_##name name;

global PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
VK_GLOBAL_FUNCTIONS(VK_DECLARE_FUNCTION)
VK_INSTANCE_FUNCTIONS(VK_DECLARE_FUNCTION)
VK_DEVICE_FUNCTIONS(VK_DECLARE_FUNCTION)

#ifdef DEBUG
global PFN_vkCreateDebugUtilsMessengerEXT vkCreateDebugUtilsMessengerEXT;
global PFN_vkDestroyDebugUtilsMessengerEXT vkDestroyDebugUtilsMessengerEXT;
#endif // DEBUG

#define VK_FRAMES_IN_FLIGHT 2
#define VK_MAX_SWAPCHAIN_IMAGES 8
#define VK_SAMPLES      VK_SAMPLE_COUNT_4_BIT // every Vulkan device supports 4x
#define VK_DEPTH_FORMAT VK_FORMAT_D32_SFLOAT

struct Vk_Buffer {
  VkBuffer buffer;
  VkDeviceMemory memory;
  void *mapped; // only for host visible buffers
};

struct Vk_Image {
  VkImage image;
  VkDeviceMemory memory;
  VkImageView view;
};

struct Vk_Frame {
  VkCommandPool command_pool;
  VkCommandBuffer command_buffer;
  VkSemaphore image_acquired;
  VkFence in_flight;
};

struct Vk_Swapchain_Image {
  VkImage image;
  VkImageView view;
  VkSemaphore render_finished; // per image, because present holds it until the image comes back
};

struct Vk_Context {
  SDL_Window *window;
  Arena *scratch;

  VkInstance instance;
  VkSurfaceKHR surface;
  VkPhysicalDevice physical_device;
  VkDevice device;
  VkQueue queue;
  u32 queue_family;

  VkSwapchainKHR swapchain;
  VkSurfaceFormatKHR surface_format;
  VkExtent2D extent;
  u32 image_count;
  Vk_Swapchain_Image images[VK_MAX_SWAPCHAIN_IMAGES];
  bool8 swapchain_dirty;
  bool8 can_capture; // swapchain images can be copied from

  // drawn into, then resolved into the swapchain image
  Vk_Image color_target;
  Vk_Image depth_target;
  float32 max_anisotropy; // 0 if unsupported

  Vk_Frame frames[VK_FRAMES_IN_FLIGHT];
  u32 frame_index;
  u32 image_index; // of the frame being recorded

#ifdef DEBUG
  VkDebugUtilsMessengerEXT debug_messenger;
  u32 validation_messages;
#endif // DEBUG
};

enum Vk_Frame_Result {
  VK_FRAME_PRESENTED,
  VK_FRAME_MINIMIZED, // nothing to draw into, wait for the window to come back
  VK_FRAME_RETRY,     // the swapchain went out of date, draw again
  VK_FRAME_FAILED,
};

#define vk_log(fmt, ...) SDL_Log("(vk) " fmt, ##__VA_ARGS__)
#define vk_log_error(fmt, ...) SDL_LogError(GOLFO_VULKAN, "(vk) " fmt, ##__VA_ARGS__)

#define VK_CHECK(call) vk_check((call), #call)

#endif // GOLF_VULKAN_H
