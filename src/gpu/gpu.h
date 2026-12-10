#define VK_CHECK(call) do { \
    VkResult vk_check_result_ = (call); \
    if (vk_check_result_ != VK_SUCCESS) { \
        fprintf(stderr, "%s:%d: %s failed with VkResult %d\n", __FILE__, __LINE__, #call, vk_check_result_); \
        exit(1); \
    } \
} while (0)

// Max bytes of shader arguments (push constants). 128 is the minimum every GPU supports.
#define GPU_ARGS_MAX_SIZE 128

#define VK_MAX_SWAPCHAIN_IMAGES 8
#define VK_DEPTH_FORMAT VK_FORMAT_D32_SFLOAT

// A piece of GPU memory, seen from both sides.
typedef struct {
    void* cpu; // read/write here from C (NULL for GPU_MEM_GPU)
    u64   gpu; // pass this to shaders, it becomes a pointer there
} GpuPtr;

// What the memory is used for. gpu_malloc() picks the right memory type.
typedef enum {
    GPU_MEM_DEFAULT,  // CPU writes, GPU reads. VRAM, the CPU should never read it (very slow).
    GPU_MEM_GPU,      // GPU only. VRAM the CPU can't map (GpuPtr.cpu is NULL), fill it with a GPU copy.
    GPU_MEM_READBACK, // GPU writes, CPU reads. System RAM, cached for the CPU.
    
    GPU_MEM_COUNT,
} GpuMemory;

// One big buffer that gpu_malloc() hands out pieces of, front to back.
typedef struct {
    VkBuffer       buffer;
    VkDeviceMemory memory;
    u8*            cpu_base;
    u64            gpu_base;
    u64            size;
    u64            offset; // next free byte
} GpuArena;

typedef struct {
    VkInstance       instance;
    VkSurfaceKHR     surface; // the window, created by the app between instance and device
    VkPhysicalDevice physical_device;
    u32              queue_family;
    VkDevice         device;
    VkQueue          queue;
    GpuArena         arenas[GPU_MEM_COUNT];

    // Shared by every pipeline: no descriptor sets, only GPU_ARGS_MAX_SIZE bytes of push constants.
    VkPipelineLayout pipeline_layout;

    // Recording and submitting work
    VkCommandPool    cmd_pool;
    VkCommandBuffer  cmd;
    VkSemaphore      timeline;       // a u64 counter the GPU bumps when work finishes
    u64              timeline_value; // last value we asked the GPU to signal

    // The window's images. Rendering borrows one, vk_submit() presents it.
    VkSwapchainKHR   swapchain;
    VkFormat         swapchain_format;
    VkExtent2D       swapchain_extent;
    u32              swapchain_image_count;
    VkImage          swapchain_images[VK_MAX_SWAPCHAIN_IMAGES];
    VkImageView      swapchain_views[VK_MAX_SWAPCHAIN_IMAGES];
    VkSemaphore      present_semaphores[VK_MAX_SWAPCHAIN_IMAGES]; // rendering into image i is done
    VkSemaphore      acquire_semaphore;      // the acquired image can be rendered into
    u32              image_index;            // the acquired image
    b32              image_acquired;         // this recording renders to image_index
    b32              swapchain_out_of_date;  // recreate before the next acquire
    u32              window_width;
    u32              window_height;

    VkImage          depth_image;
    VkDeviceMemory   depth_memory;
    VkImageView      depth_view;
} VulkanContext;


void vk_create_instance(VulkanContext* vk, const char* const* extensions, u32 extension_count);
void vk_pick_physical_device(VulkanContext* vk);
void vk_create_device(VulkanContext* vk);
void vk_create_pipeline_layout(VulkanContext* vk);
void vk_create_commands(VulkanContext* vk);
void vk_create_swapchain(VulkanContext* vk, u32 width, u32 height);
void vk_destroy(VulkanContext* vk);

u32    vk_find_memory_type(VulkanContext* vk, u32 type_bits, VkMemoryPropertyFlags wanted);
void   vk_create_arena(VulkanContext* vk, GpuArena* arena, u64 size, VkMemoryPropertyFlags wanted);
void   vk_create_arenas(VulkanContext* vk);
void   vk_destroy_arena(VulkanContext* vk, GpuArena* arena);
GpuPtr gpu_malloc(VulkanContext* vk, u64 size, u64 align, GpuMemory memory);

VkPipeline vk_create_compute_pipeline(VulkanContext* vk, const char* spv_path, const char* kernel_name);
VkPipeline vk_create_graphics_pipeline(VulkanContext* vk, const char* spv_path, const char* vertex_name,
                                       const char* fragment_name, VkPrimitiveTopology topology,
                                       b32 depth_test, b32 alpha_blend);
void       vk_destroy_pipeline(VulkanContext* vk, VkPipeline pipeline);

void vk_wait(VulkanContext* vk, u64 value);
void vk_begin(VulkanContext* vk);
void vk_dispatch(VulkanContext* vk, VkPipeline pipeline, const void* args, u32 args_size, u32 group_count);
void vk_begin_rendering(VulkanContext* vk, const f32* clear_color);
void vk_set_scissor(VulkanContext* vk, VkRect2D rect);
void vk_draw(VulkanContext* vk, VkPipeline pipeline, const void* args, u32 args_size, u32 vertex_count);
void vk_end_rendering(VulkanContext* vk);
void vk_barrier(VulkanContext* vk, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access);
u64  vk_submit(VulkanContext* vk);
