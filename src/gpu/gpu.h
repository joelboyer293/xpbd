#define VK_CHECK(call) do { \
    VkResult vk_check_result_ = (call); \
    if (vk_check_result_ != VK_SUCCESS) { \
        fprintf(stderr, "%s:%d: %s failed with VkResult %d\n", __FILE__, __LINE__, #call, vk_check_result_); \
        exit(1); \
    } \
} while (0)

// Max bytes of shader arguments (push constants). 128 is the minimum every GPU supports.
#define GPU_ARGS_MAX_SIZE 128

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
    VkPhysicalDevice physical_device;
    u32              queue_family;
    VkDevice         device;
    VkQueue          queue;
    GpuArena         arenas[GPU_MEM_COUNT];

    // Shared by every compute pipeline: no descriptor sets, only GPU_ARGS_MAX_SIZE bytes of push constants.
    VkPipelineLayout pipeline_layout;

    // Recording and submitting work
    VkCommandPool    cmd_pool;
    VkCommandBuffer  cmd;
    VkSemaphore      timeline;       // a u64 counter the GPU bumps when work finishes
    u64              timeline_value; // last value we asked the GPU to signal
} VulkanContext;


void vk_create_instance(VulkanContext* vk);
void vk_pick_physical_device(VulkanContext* vk);
void vk_create_device(VulkanContext* vk);
void vk_create_pipeline_layout(VulkanContext* vk);
void vk_create_commands(VulkanContext* vk);
void vk_destroy(VulkanContext* vk);

u32    vk_find_memory_type(VulkanContext* vk, u32 type_bits, VkMemoryPropertyFlags wanted);
void   vk_create_arena(VulkanContext* vk, GpuArena* arena, u64 size, VkMemoryPropertyFlags wanted);
void   vk_create_arenas(VulkanContext* vk);
void   vk_destroy_arena(VulkanContext* vk, GpuArena* arena);
GpuPtr gpu_malloc(VulkanContext* vk, u64 size, u64 align, GpuMemory memory);

VkPipeline vk_create_compute_pipeline(VulkanContext* vk, const char* spv_path, const char* kernel_name);
void       vk_destroy_pipeline(VulkanContext* vk, VkPipeline pipeline);

void vk_wait(VulkanContext* vk, u64 value);
void vk_begin(VulkanContext* vk);
void vk_dispatch(VulkanContext* vk, VkPipeline pipeline, const void* args, u32 args_size, u32 group_count);
void vk_barrier(VulkanContext* vk, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access);
u64  vk_submit(VulkanContext* vk);
