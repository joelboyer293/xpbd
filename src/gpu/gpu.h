#include <vulkan/vulkan.h>

#define VK_CHECK(call) do { \
    VkResult vk_check_result_ = (call); \
    if (vk_check_result_ != VK_SUCCESS) { \
        fprintf(stderr, "%s:%d: %s failed with VkResult %d\n", __FILE__, __LINE__, #call, vk_check_result_); \
        exit(1); \
    } \
} while (0)

typedef struct {
    VkInstance instance;
} VulkanContext;