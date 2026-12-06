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

        // Find the first queue family that can run compute shaders.
        VkQueueFamilyProperties families[16];
        u32 family_count = ARR_LEN(families);
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &family_count, families);

        u32 compute_family = UINT32_MAX;
        for (u32 f = 0; f < family_count; f++) {
            if (families[f].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                compute_family = f;
                break;
            }
        }
        if (compute_family == UINT32_MAX) continue;

        b32 is_discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        if (vk->physical_device == VK_NULL_HANDLE || is_discrete) {
            vk->physical_device = devices[i];
            vk->queue_family    = compute_family;
            chosen_props        = props;
        }
        if (is_discrete) break;
    }

    if (vk->physical_device == VK_NULL_HANDLE) {
        fprintf(stderr, "No Vulkan 1.3 GPU with a compute queue found\n");
        exit(1);
    }
    printf("GPU: %s (queue family %u)\n", chosen_props.deviceName, vk->queue_family);
}

void vk_create_device(VulkanContext* vk) {
    // Vulkan 1.3 features
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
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
    VkDeviceCreateInfo device_info = {
        .sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext                = &features12,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos    = &queue_info,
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

// The one pipeline layout every compute pipeline uses:
// no descriptor sets, just GPU_ARGS_MAX_SIZE bytes of push constants.
void vk_create_pipeline_layout(VulkanContext* vk) {
    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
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

// Builds a compute pipeline from a SPIR-V file.
VkPipeline vk_create_compute_pipeline(VulkanContext* vk, const char* spv_path) {
    // Read the whole .spv file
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

    VkComputePipelineCreateInfo pipeline_info = {
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = {
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = module,
            .pName  = "main", // entry point function in the shader
        },
        .layout = vk->pipeline_layout,
    };
    VkPipeline pipeline;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    // The pipeline has its own compiled copy, the module is no longer needed.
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
    vkCmdPushConstants(vk->cmd, vk->pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, args_size, args);
    vkCmdDispatch(vk->cmd, group_count, 1, 1);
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

// Ends recording and sends it to the GPU. Returns the timeline value
// that will be reached when the GPU is done. Pass it to vk_wait().
u64 vk_submit(VulkanContext* vk) {
    // Once we have waited, the CPU may read GPU results and write over them.
    vk_barrier(vk, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_HOST_WRITE_BIT);
    VK_CHECK(vkEndCommandBuffer(vk->cmd));

    vk->timeline_value++;
    VkCommandBufferSubmitInfo cmd_info = {
        .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = vk->cmd,
    };
    VkSemaphoreSubmitInfo signal_info = {
        .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = vk->timeline,
        .value     = vk->timeline_value,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 submit = {
        .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount   = 1,
        .pCommandBufferInfos      = &cmd_info,
        .signalSemaphoreInfoCount = 1,
        .pSignalSemaphoreInfos    = &signal_info,
    };
    VK_CHECK(vkQueueSubmit2(vk->queue, 1, &submit, VK_NULL_HANDLE));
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
    for (u32 i = 0; i < GPU_MEM_COUNT; i++) {
        vk_destroy_arena(vk, &vk->arenas[i]);
    }
    vkDestroyDevice(vk->device, NULL);
    vkDestroyInstance(vk->instance, NULL);
}
