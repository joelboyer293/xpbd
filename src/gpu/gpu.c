void vk_create_instance(VulkanContext* vk) {
    const char* layers[] = { "VK_LAYER_KHRONOS_validation" };

    VkApplicationInfo app_info = {
        .sType      = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion = VK_API_VERSION_1_3,
    };
    VkInstanceCreateInfo instance_info = {
        .sType               = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo    = &app_info,
        .enabledLayerCount   = (u32)ARR_LEN(layers),
        .ppEnabledLayerNames = layers,
    };
    VK_CHECK(vkCreateInstance(&instance_info, NULL, &vk->instance));
}

void vk_destroy(VulkanContext* vk) {
    vkDestroyInstance(vk->instance, NULL);
}

