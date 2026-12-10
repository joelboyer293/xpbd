// `extensions` are the instance extensions the window system needs (SDL_Vulkan_GetInstanceExtensions).
void vk_create_instance(VulkanContext* vk, const char* const* extensions, u32 extension_count) {
    const char* layers[] = { "VK_LAYER_KHRONOS_validation" };

    VkApplicationInfo app_info = {
        .sType      = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion = VK_API_VERSION_1_3,
    };
    VkInstanceCreateInfo instance_info = {
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo        = &app_info,
        .enabledLayerCount       = (u32)ARR_LEN(layers),
        .ppEnabledLayerNames     = layers,
        .enabledExtensionCount   = extension_count,
        .ppEnabledExtensionNames = extensions,
    };
    VK_CHECK(vkCreateInstance(&instance_info, NULL, &vk->instance));
}

void vk_pick_physical_device(VulkanContext* vk) {
    VkPhysicalDevice devices[16];
    u32 device_count = ARR_LEN(devices);
    VK_CHECK(vkEnumeratePhysicalDevices(vk->instance, &device_count, devices));

    vk->physical_device = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties chosen_props = {0};

    for (u32 i = 0; i < device_count; i++) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(devices[i], &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;

        // Find the first queue family that can do everything: compute, graphics and presenting to the window.
        VkQueueFamilyProperties families[16];
        u32 family_count = ARR_LEN(families);
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &family_count, families);

        u32 family = UINT32_MAX;
        for (u32 f = 0; f < family_count; f++) {
            VkQueueFlags wanted = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT;
            VkBool32 can_present = VK_FALSE;
            VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], f, vk->surface, &can_present));
            if ((families[f].queueFlags & wanted) == wanted && can_present) {
                family = f;
                break;
            }
        }
        if (family == UINT32_MAX) continue;

        b32 is_discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        if (vk->physical_device == VK_NULL_HANDLE || is_discrete) {
            vk->physical_device = devices[i];
            vk->queue_family    = family;
            chosen_props        = props;
        }
        if (is_discrete) break;
    }

    if (vk->physical_device == VK_NULL_HANDLE) {
        fprintf(stderr, "No Vulkan 1.3 GPU with a compute + graphics + present queue found\n");
        exit(1);
    }
    printf("GPU: %s (queue family %u)\n", chosen_props.deviceName, vk->queue_family);
}

void vk_create_device(VulkanContext* vk) {
    // Vulkan 1.3 features
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE, // vkCmdBeginRendering, no render passes or framebuffers
        .shaderDemoteToHelperInvocation = VK_TRUE, // `discard` in fragment shaders
    };
    // Vulkan 1.2 features
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext               = &features13,
        .bufferDeviceAddress = VK_TRUE, // 64-bit GPU pointers
        .timelineSemaphore   = VK_TRUE, // a u64 counter we can wait on
        .scalarBlockLayout   = VK_TRUE, // C struct layout (slangc -fvk-use-scalar-layout)
    };

    f32 priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = vk->queue_family,
        .queueCount       = 1,
        .pQueuePriorities = &priority,
    };
    // Vulkan 1.1 features
    VkPhysicalDeviceVulkan11Features features11 = {
        .sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        .pNext                = &features12,
        .shaderDrawParameters = VK_TRUE, // SV_VertexID in vertex shaders
    };

    const char* extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo device_info = {
        .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext                   = &features11,
        .queueCreateInfoCount    = 1,
        .pQueueCreateInfos       = &queue_info,
        .enabledExtensionCount   = (u32)ARR_LEN(extensions),
        .ppEnabledExtensionNames = extensions,
    };
    VK_CHECK(vkCreateDevice(vk->physical_device, &device_info, NULL, &vk->device));

    vkGetDeviceQueue(vk->device, vk->queue_family, 0, &vk->queue);
}

// Returns the index of a memory type that is allowed by type_bits
// and has all the wanted property flags.
u32 vk_find_memory_type(VulkanContext* vk, u32 type_bits, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(vk->physical_device, &props);

    for (u32 i = 0; i < props.memoryTypeCount; i++) {
        b32 allowed   = (type_bits & (1u << i)) != 0;
        b32 has_flags = (props.memoryTypes[i].propertyFlags & wanted) == wanted;
        if (allowed && has_flags) return i;
    }
    fprintf(stderr, "No memory type with flags 0x%x found\n", wanted);
    exit(1);
}

// Creates one big buffer in memory with the `wanted` flags.
// If the CPU can see that memory, it stays mapped forever. We always know its GPU address.
void vk_create_arena(VulkanContext* vk, GpuArena* arena, u64 size, VkMemoryPropertyFlags wanted) {
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size  = size,
        .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT // shaders reach it through pointers
               | VK_BUFFER_USAGE_TRANSFER_SRC_BIT          // copies, for uploading into VRAM later
               | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    };
    VK_CHECK(vkCreateBuffer(vk->device, &buffer_info, NULL, &arena->buffer));

    VkMemoryRequirements reqs;
    vkGetBufferMemoryRequirements(vk->device, arena->buffer, &reqs);

    // Without this flag, vkGetBufferDeviceAddress is not allowed on the buffer.
    VkMemoryAllocateFlagsInfo flags_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
    VkMemoryAllocateInfo alloc_info = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext           = &flags_info,
        .allocationSize  = reqs.size,
        .memoryTypeIndex = vk_find_memory_type(vk, reqs.memoryTypeBits, wanted),
    };
    VK_CHECK(vkAllocateMemory(vk->device, &alloc_info, NULL, &arena->memory));
    VK_CHECK(vkBindBufferMemory(vk->device, arena->buffer, arena->memory, 0));

    void* mapped = NULL;
    if (wanted & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        VK_CHECK(vkMapMemory(vk->device, arena->memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    }

    VkBufferDeviceAddressInfo address_info = {
        .sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = arena->buffer,
    };
    arena->cpu_base = mapped;
    arena->gpu_base = vkGetBufferDeviceAddress(vk->device, &address_info);
    arena->size     = size;
    arena->offset   = 0;

    printf("GPU arena: %llu MB, memory type %u, gpu address 0x%llx\n",
           (unsigned long long)(size >> 20), alloc_info.memoryTypeIndex,
           (unsigned long long)arena->gpu_base);
}

// Creates one arena per GpuMemory kind.
void vk_create_arenas(VulkanContext* vk) {
    vk_create_arena(vk, &vk->arenas[GPU_MEM_DEFAULT], 32ull << 20,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vk_create_arena(vk, &vk->arenas[GPU_MEM_GPU], 256ull << 20,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vk_create_arena(vk, &vk->arenas[GPU_MEM_READBACK], 64ull << 20,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                    VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
}

void vk_destroy_arena(VulkanContext* vk, GpuArena* arena) {
    vkDestroyBuffer(vk->device, arena->buffer, NULL);
    vkFreeMemory(vk->device, arena->memory, NULL); // also unmaps
}

// Bump allocator: hands out the next `size` bytes of `memory`, starting at a multiple of `align`.
// align must be a power of two. Memory is never freed one piece at a time.
GpuPtr gpu_malloc(VulkanContext* vk, u64 size, u64 align, GpuMemory memory) {
    assert(align != 0 && (align & (align - 1)) == 0);
    GpuArena* arena = &vk->arenas[memory];

    u64 start = (arena->offset + align - 1) & ~(align - 1);
    if (start > arena->size || size > arena->size - start) { // written this way so it can't overflow
        fprintf(stderr, "gpu_malloc: out of memory (%llu bytes asked, %llu used of %llu)\n",
                (unsigned long long)size, (unsigned long long)arena->offset,
                (unsigned long long)arena->size);
        exit(1);
    }
    arena->offset = start + size;

    GpuPtr ptr = {
        .cpu = arena->cpu_base ? arena->cpu_base + start : NULL,
        .gpu = arena->gpu_base + start,
    };
    return ptr;
}

// The one pipeline layout every pipeline uses:
// no descriptor sets, just GPU_ARGS_MAX_SIZE bytes of push constants that every shader stage can read.
void vk_create_pipeline_layout(VulkanContext* vk) {
    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_ALL,
        .offset     = 0,
        .size       = GPU_ARGS_MAX_SIZE,
    };
    VkPipelineLayoutCreateInfo layout_info = {
        .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges    = &push_range,
    };
    VK_CHECK(vkCreatePipelineLayout(vk->device, &layout_info, NULL, &vk->pipeline_layout));
}

// Loads a SPIR-V file. Destroy the module once the pipelines using it are created.
static VkShaderModule vk_load_shader_module(VulkanContext* vk, const char* spv_path) {
    FILE* file = fopen(spv_path, "rb");
    if (!file) {
        fprintf(stderr, "Could not open %s\n", spv_path);
        exit(1);
    }
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (file_size <= 0 || file_size % 4 != 0) {
        fprintf(stderr, "Bad SPIR-V file %s\n", spv_path);
        exit(1);
    }
    u32* code = malloc((size_t)file_size);
    size_t read = fread(code, 1, (size_t)file_size, file);
    fclose(file);
    if (read != (size_t)file_size) {
        fprintf(stderr, "Could not read %s\n", spv_path);
        exit(1);
    }

    VkShaderModuleCreateInfo module_info = {
        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = (size_t)file_size, // in bytes, even though pCode is u32*
        .pCode    = code,
    };
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(vk->device, &module_info, NULL, &module));
    free(code);
    return module;
}

// Builds a compute pipeline from a SPIR-V file.
VkPipeline vk_create_compute_pipeline(VulkanContext* vk, const char* spv_path, const char* kernel_name) {
    VkShaderModule module = vk_load_shader_module(vk, spv_path);

    VkComputePipelineCreateInfo pipeline_info = {
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = module,
            .pName  = kernel_name, 
        },
        .layout = vk->pipeline_layout,
    };
    VkPipeline pipeline;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    // The pipeline has its own compiled copy, the module is no longer needed.
    vkDestroyShaderModule(vk->device, module, NULL);
    return pipeline;
}

// Builds a graphics pipeline from a SPIR-V file holding both entry points.
// No vertex buffers: the vertex shader reads its data through pointers, indexed by SV_VertexID.
// depth_test: test against and write the depth image (3D). Off for 2D drawn on top, like UI.
// alpha_blend: blend with what's already drawn using the output's alpha.
VkPipeline vk_create_graphics_pipeline(VulkanContext* vk, const char* spv_path, const char* vertex_name,
                                       const char* fragment_name, VkPrimitiveTopology topology,
                                       b32 depth_test, b32 alpha_blend) {
    VkShaderModule module = vk_load_shader_module(vk, spv_path);

    VkPipelineShaderStageCreateInfo stages[] = {
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_VERTEX_BIT,
            .module = module,
            .pName  = vertex_name,
        },
        {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = module,
            .pName  = fragment_name,
        },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = topology,
    };
    // Viewport and scissor are set in vk_begin_rendering(), so the pipeline doesn't depend on the window size.
    VkPipelineViewportStateCreateInfo viewport = {
        .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount  = 1,
    };
    VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = (u32)ARR_LEN(dynamic_states),
        .pDynamicStates    = dynamic_states,
    };
    VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode    = VK_CULL_MODE_NONE,
        .frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth   = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo depth = {
        .sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable  = depth_test ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = depth_test ? VK_TRUE : VK_FALSE,
        .depthCompareOp   = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    // color = src * src_alpha + dst * (1 - src_alpha)
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable         = alpha_blend ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp        = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp        = VK_BLEND_OP_ADD,
        .colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments    = &blend_attachment,
    };
    // With dynamic rendering the pipeline only needs the formats of the images it draws into.
    VkPipelineRenderingCreateInfo rendering = {
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = 1,
        .pColorAttachmentFormats = &vk->swapchain_format,
        .depthAttachmentFormat   = VK_DEPTH_FORMAT,
    };
    VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext               = &rendering,
        .stageCount          = (u32)ARR_LEN(stages),
        .pStages             = stages,
        .pVertexInputState   = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState      = &viewport,
        .pRasterizationState = &rasterization,
        .pMultisampleState   = &multisample,
        .pDepthStencilState  = &depth,
        .pColorBlendState    = &blend,
        .pDynamicState       = &dynamic,
        .layout              = vk->pipeline_layout,
    };
    VkPipeline pipeline;
    VK_CHECK(vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    vkDestroyShaderModule(vk->device, module, NULL);
    return pipeline;
}

// One command pool, one command buffer, one timeline semaphore.
void vk_create_commands(VulkanContext* vk) {
    VkCommandPoolCreateInfo pool_info = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, // recordings are short-lived
        .queueFamilyIndex = vk->queue_family,
    };
    VK_CHECK(vkCreateCommandPool(vk->device, &pool_info, NULL, &vk->cmd_pool));

    VkCommandBufferAllocateInfo cmd_info = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = vk->cmd_pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(vk->device, &cmd_info, &vk->cmd));

    // A plain semaphore is binary (on/off). This makes it a timeline: a u64 counter.
    VkSemaphoreTypeCreateInfo type_info = {
        .sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue  = 0,
    };
    VkSemaphoreCreateInfo semaphore_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &type_info,
    };
    VK_CHECK(vkCreateSemaphore(vk->device, &semaphore_info, NULL, &vk->timeline));
    vk->timeline_value = 0;
}

static VkSemaphore vk_create_binary_semaphore(VulkanContext* vk) {
    VkSemaphoreCreateInfo semaphore_info = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkSemaphore semaphore;
    VK_CHECK(vkCreateSemaphore(vk->device, &semaphore_info, NULL, &semaphore));
    return semaphore;
}

static VkImageView vk_create_image_view(VulkanContext* vk, VkImage image, VkFormat format, VkImageAspectFlags aspect) {
    VkImageViewCreateInfo view_info = {
        .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image            = image,
        .viewType         = VK_IMAGE_VIEW_TYPE_2D,
        .format           = format,
        .subresourceRange = { .aspectMask = aspect, .levelCount = 1, .layerCount = 1 },
    };
    VkImageView view;
    VK_CHECK(vkCreateImageView(vk->device, &view_info, NULL, &view));
    return view;
}

// Destroys what vk_create_swapchain() made, except the swapchain itself.
static void vk_destroy_swapchain_images(VulkanContext* vk) {
    for (u32 i = 0; i < vk->swapchain_image_count; i++) {
        vkDestroyImageView(vk->device, vk->swapchain_views[i], NULL);
        vkDestroySemaphore(vk->device, vk->present_semaphores[i], NULL);
    }
    vkDestroyImageView(vk->device, vk->depth_view, NULL);
    vkDestroyImage(vk->device, vk->depth_image, NULL);
    vkFreeMemory(vk->device, vk->depth_memory, NULL);
}

// Creates the swapchain (the window's images) and a depth image of the same size.
// Calling it again recreates them: vk_begin_rendering() does so when Vulkan reports them out of date.
void vk_create_swapchain(VulkanContext* vk, u32 width, u32 height) {
    VkSwapchainKHR old_swapchain = vk->swapchain;
    if (old_swapchain != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vk->device);
        vk_destroy_swapchain_images(vk);
    }
    vk->window_width          = width;
    vk->window_height         = height;
    vk->swapchain_out_of_date = false;

    VkSurfaceCapabilitiesKHR caps;
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->physical_device, vk->surface, &caps));

    // Usually the window system dictates the size. UINT32_MAX means we choose it (Wayland).
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width  = CLAMP(width,  caps.minImageExtent.width,  caps.maxImageExtent.width);
        extent.height = CLAMP(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    // One more than the minimum, so we don't wait on the window system for a free image.
    u32 image_count = caps.minImageCount + 1;
    if (caps.maxImageCount != 0 && image_count > caps.maxImageCount) image_count = caps.maxImageCount;
    if (image_count > VK_MAX_SWAPCHAIN_IMAGES) image_count = VK_MAX_SWAPCHAIN_IMAGES;

    // Plain 8-bit BGRA: colours written by shaders reach the screen as is, no sRGB conversion.
    VkSurfaceFormatKHR formats[64];
    u32 format_count = ARR_LEN(formats);
    VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(vk->physical_device, vk->surface, &format_count, formats));
    VkSurfaceFormatKHR format = formats[0];
    for (u32 i = 0; i < format_count; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format = formats[i];
            break;
        }
    }

    VkSwapchainCreateInfoKHR swapchain_info = {
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = vk->surface,
        .minImageCount    = image_count,
        .imageFormat      = format.format,
        .imageColorSpace  = format.colorSpace,
        .imageExtent      = extent,
        .imageArrayLayers = 1,
        .imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform     = caps.currentTransform,
        .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode      = VK_PRESENT_MODE_FIFO_KHR, // vsync, always supported
        .clipped          = VK_TRUE,
        .oldSwapchain     = old_swapchain,
    };
    VK_CHECK(vkCreateSwapchainKHR(vk->device, &swapchain_info, NULL, &vk->swapchain));
    if (old_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(vk->device, old_swapchain, NULL);
    }
    vk->swapchain_format = format.format;
    vk->swapchain_extent = extent;

    vk->swapchain_image_count = ARR_LEN(vk->swapchain_images);
    VK_CHECK(vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->swapchain_image_count, vk->swapchain_images));
    for (u32 i = 0; i < vk->swapchain_image_count; i++) {
        vk->swapchain_views[i]    = vk_create_image_view(vk, vk->swapchain_images[i], vk->swapchain_format, VK_IMAGE_ASPECT_COLOR_BIT);
        vk->present_semaphores[i] = vk_create_binary_semaphore(vk);
    }
    if (vk->acquire_semaphore == VK_NULL_HANDLE) {
        vk->acquire_semaphore = vk_create_binary_semaphore(vk);
    }

    // Images can't live in the buffer arenas: the depth image gets its own allocation.
    VkImageCreateInfo depth_info = {
        .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType   = VK_IMAGE_TYPE_2D,
        .format      = VK_DEPTH_FORMAT,
        .extent      = { extent.width, extent.height, 1 },
        .mipLevels   = 1,
        .arrayLayers = 1,
        .samples     = VK_SAMPLE_COUNT_1_BIT,
        .tiling      = VK_IMAGE_TILING_OPTIMAL,
        .usage       = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
    };
    VK_CHECK(vkCreateImage(vk->device, &depth_info, NULL, &vk->depth_image));

    VkMemoryRequirements reqs;
    vkGetImageMemoryRequirements(vk->device, vk->depth_image, &reqs);
    VkMemoryAllocateInfo alloc_info = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = reqs.size,
        .memoryTypeIndex = vk_find_memory_type(vk, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    VK_CHECK(vkAllocateMemory(vk->device, &alloc_info, NULL, &vk->depth_memory));
    VK_CHECK(vkBindImageMemory(vk->device, vk->depth_image, vk->depth_memory, 0));
    vk->depth_view = vk_create_image_view(vk, vk->depth_image, VK_DEPTH_FORMAT, VK_IMAGE_ASPECT_DEPTH_BIT);

    printf("Swapchain: %ux%u, %u images\n", extent.width, extent.height, vk->swapchain_image_count);
}

// Blocks the CPU until the GPU has reached `value` on the timeline.
void vk_wait(VulkanContext* vk, u64 value) {
    VkSemaphoreWaitInfo wait_info = {
        .sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores    = &vk->timeline,
        .pValues        = &value,
    };
    VK_CHECK(vkWaitSemaphores(vk->device, &wait_info, UINT64_MAX));
}

// Starts recording, throwing away the previous recording.
void vk_begin(VulkanContext* vk) {
    // The GPU may still be running the previous recording: wait for it before resetting.
    // Returns at once if it already finished.
    vk_wait(vk, vk->timeline_value);
    VK_CHECK(vkResetCommandPool(vk->device, vk->cmd_pool, 0));
    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_CHECK(vkBeginCommandBuffer(vk->cmd, &begin_info));
}

// Runs `pipeline` with `group_count` thread groups. `args` (args_size bytes)
// becomes the shader's `uniform` parameter.
void vk_dispatch(VulkanContext* vk, VkPipeline pipeline, const void* args, u32 args_size, u32 group_count) {
    assert(args_size <= GPU_ARGS_MAX_SIZE && args_size % 4 == 0);
    vkCmdBindPipeline(vk->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdPushConstants(vk->cmd, vk->pipeline_layout, VK_SHADER_STAGE_ALL, 0, args_size, args);
    vkCmdDispatch(vk->cmd, group_count, 1, 1);
}

// Starts drawing into the window. The first call in a recording borrows a swapchain image
// (vk_submit() presents it) and must clear it: pass an RGBA colour. Later calls pass NULL to draw on top.
void vk_begin_rendering(VulkanContext* vk, const f32* clear_color) {
    b32 first = !vk->image_acquired;
    if (first) {
        assert(clear_color != NULL);
        if (vk->swapchain_out_of_date) {
            vk_create_swapchain(vk, vk->window_width, vk->window_height);
        }
        VkResult result = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX, vk->acquire_semaphore,
                                                VK_NULL_HANDLE, &vk->image_index);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            vk_create_swapchain(vk, vk->window_width, vk->window_height);
            result = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX, vk->acquire_semaphore,
                                           VK_NULL_HANDLE, &vk->image_index);
        }
        if (result == VK_SUBOPTIMAL_KHR) { // still usable, recreate it next time
            vk->swapchain_out_of_date = true;
            result = VK_SUCCESS;
        }
        VK_CHECK(result);
        vk->image_acquired = true;
    }

    // First call: the old contents are thrown away (UNDEFINED) and the images become attachments.
    // Later calls: the layouts stay, the barrier only orders these draws after the previous ones.
    VkImageMemoryBarrier2 barriers[] = {
        {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, // where vk_submit() waits for the acquire
            .srcAccessMask       = first ? VK_ACCESS_2_NONE : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstAccessMask       = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout           = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .newLayout           = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = vk->swapchain_images[vk->image_index],
            .subresourceRange    = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
        },
        {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask       = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            .dstAccessMask       = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .oldLayout           = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .newLayout           = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = vk->depth_image,
            .subresourceRange    = { .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1 },
        },
    };
    VkDependencyInfo dep = {
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = (u32)ARR_LEN(barriers),
        .pImageMemoryBarriers    = barriers,
    };
    vkCmdPipelineBarrier2(vk->cmd, &dep);

    VkAttachmentLoadOp load_op = clear_color ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    VkRenderingAttachmentInfo color = {
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = vk->swapchain_views[vk->image_index],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp      = load_op,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
    };
    if (clear_color) {
        for (u32 i = 0; i < 4; i++) color.clearValue.color.float32[i] = clear_color[i];
    }
    VkRenderingAttachmentInfo depth = {
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = vk->depth_view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp      = load_op,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue  = { .depthStencil = { .depth = 1.0f } },
    };
    VkRenderingInfo rendering_info = {
        .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea           = { .extent = vk->swapchain_extent },
        .layerCount           = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments    = &color,
        .pDepthAttachment     = &depth,
    };
    vkCmdBeginRendering(vk->cmd, &rendering_info);

    // A negative height flips Y so that +Y is up in clip space, like OpenGL and raymath.
    f32 width  = (f32)vk->swapchain_extent.width;
    f32 height = (f32)vk->swapchain_extent.height;
    VkViewport viewport = { .x = 0.0f, .y = height, .width = width, .height = -height, .minDepth = 0.0f, .maxDepth = 1.0f };
    VkRect2D   scissor  = { .extent = vk->swapchain_extent };
    vkCmdSetViewport(vk->cmd, 0, 1, &viewport);
    vkCmdSetScissor(vk->cmd, 0, 1, &scissor);
}

// Only pixels inside `rect` (window pixels, top-left origin) are drawn, until the next call
// or the next vk_begin_rendering(), which resets it to the whole window.
void vk_set_scissor(VulkanContext* vk, VkRect2D rect) {
    vkCmdSetScissor(vk->cmd, 0, 1, &rect);
}

// Runs `pipeline` for `vertex_count` vertices, between vk_begin_rendering() and vk_end_rendering().
// `args` (args_size bytes) becomes the shaders' `uniform` parameter.
void vk_draw(VulkanContext* vk, VkPipeline pipeline, const void* args, u32 args_size, u32 vertex_count) {
    assert(args_size <= GPU_ARGS_MAX_SIZE && args_size % 4 == 0);
    vkCmdBindPipeline(vk->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdPushConstants(vk->cmd, vk->pipeline_layout, VK_SHADER_STAGE_ALL, 0, args_size, args);
    vkCmdDraw(vk->cmd, vertex_count, 1, 0, 0);
}

void vk_end_rendering(VulkanContext* vk) {
    vkCmdEndRendering(vk->cmd);
}

// Everything recorded before finishes (and its writes are visible)
// before anything recorded after starts. Put one between dependent dispatches.
void vk_barrier(VulkanContext* vk, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 barrier = {
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask  = dst_stage,
        .dstAccessMask = dst_access,
    };
    VkDependencyInfo dep = {
        .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers    = &barrier,
    };
    vkCmdPipelineBarrier2(vk->cmd, &dep);
}

// Ends recording and sends it to the GPU, then presents the swapchain image if the recording rendered to one.
// Returns the timeline value that will be reached when the GPU is done. Pass it to vk_wait().
u64 vk_submit(VulkanContext* vk) {
    b32 present = vk->image_acquired;
    if (present) {
        VkImageMemoryBarrier2 to_present = {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask       = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_NONE, // the present semaphore does the waiting
            .dstAccessMask       = VK_ACCESS_2_NONE,
            .oldLayout           = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = vk->swapchain_images[vk->image_index],
            .subresourceRange    = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
        };
        VkDependencyInfo dep = {
            .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers    = &to_present,
        };
        vkCmdPipelineBarrier2(vk->cmd, &dep);
    }

    // Once we have waited, the CPU may read GPU results and write over them.
    vk_barrier(vk, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_HOST_WRITE_BIT);
    VK_CHECK(vkEndCommandBuffer(vk->cmd));

    vk->timeline_value++;
    VkCommandBufferSubmitInfo cmd_info = {
        .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = vk->cmd,
    };
    // Only rendering waits for the acquired image: work recorded before it starts right away.
    VkSemaphoreSubmitInfo wait_info = {
        .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = vk->acquire_semaphore,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    VkSemaphoreSubmitInfo signal_infos[] = {
        {
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = vk->timeline,
            .value     = vk->timeline_value,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
        {
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = vk->present_semaphores[vk->image_index],
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
    };
    VkSubmitInfo2 submit = {
        .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount   = present ? 1 : 0,
        .pWaitSemaphoreInfos      = &wait_info,
        .commandBufferInfoCount   = 1,
        .pCommandBufferInfos      = &cmd_info,
        .signalSemaphoreInfoCount = present ? 2 : 1,
        .pSignalSemaphoreInfos    = signal_infos,
    };
    VK_CHECK(vkQueueSubmit2(vk->queue, 1, &submit, VK_NULL_HANDLE));

    if (present) {
        VkPresentInfoKHR present_info = {
            .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores    = &vk->present_semaphores[vk->image_index],
            .swapchainCount     = 1,
            .pSwapchains        = &vk->swapchain,
            .pImageIndices      = &vk->image_index,
        };
        VkResult result = vkQueuePresentKHR(vk->queue, &present_info);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
            vk->swapchain_out_of_date = true; // recreated by the next vk_begin_rendering()
        } else {
            VK_CHECK(result);
        }
        vk->image_acquired = false;
    }
    return vk->timeline_value;
}

// Waits for the GPU to finish everything first, so it's safe to call any time.
void vk_destroy_pipeline(VulkanContext* vk, VkPipeline pipeline) {
    vkDeviceWaitIdle(vk->device);
    vkDestroyPipeline(vk->device, pipeline, NULL);
}

// Destroy your own pipelines with vk_destroy_pipeline() before calling this.
void vk_destroy(VulkanContext* vk) {
    vkDeviceWaitIdle(vk->device);
    vkDestroySemaphore(vk->device, vk->timeline, NULL);
    vkDestroyCommandPool(vk->device, vk->cmd_pool, NULL); // frees its command buffers too
    vkDestroyPipelineLayout(vk->device, vk->pipeline_layout, NULL);
    vk_destroy_swapchain_images(vk);
    vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
    vkDestroySemaphore(vk->device, vk->acquire_semaphore, NULL);
    for (u32 i = 0; i < GPU_MEM_COUNT; i++) {
        vk_destroy_arena(vk, &vk->arenas[i]);
    }
    vkDestroyDevice(vk->device, NULL);
    vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
    vkDestroyInstance(vk->instance, NULL);
}
