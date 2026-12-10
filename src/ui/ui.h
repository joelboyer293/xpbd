// Clay UI drawn with Vulkan.
//
// Every frame:
//     clay_ui_begin(&ui, ...);     // after vk_begin(): clay_ui_draw() writes GPU memory the previous frame used
//     CLAY({ ... }) { ... }        // declare the layout
//     vk_begin_rendering(&vk, NULL);
//     clay_ui_draw(&ui, &vk);
//     vk_end_rendering(&vk);
//
// Supported: rectangles (rounded corners), text, borders (square corners), clipping.
// Images and custom elements are not drawn.

#define UI_MAX_QUADS   16384
#define UI_MAX_BATCHES 64      // one per clip region
#define UI_ATLAS_SIZE  256     // pixels, square
#define UI_FONT_PIXELS 20.0f   // size the font is baked at, other sizes are scaled from it
#define UI_FIRST_CHAR  32      // ' '
#define UI_CHAR_COUNT  95      // up to '~'

// Quads drawn with the same scissor rectangle
typedef struct {
    u32      first_quad;
    u32      quad_count;
    VkRect2D scissor;
} UiBatch;

typedef struct {
    VkPipeline      pipeline;
    GpuPtr          atlas;  // UI_ATLAS_SIZE * UI_ATLAS_SIZE bytes, one per pixel
    stbtt_bakedchar glyphs[UI_CHAR_COUNT];
    f32             ascent; // pixels from the top of a line to the baseline, at UI_FONT_PIXELS

    GpuPtr          quads;  // UiQuad[UI_MAX_QUADS], rewritten every frame
    u32             quad_count;
    UiBatch         batches[UI_MAX_BATCHES];
    u32             batch_count;
    VkExtent2D      screen;

    void*           clay_memory;
} ClayUI;

void clay_ui_create(ClayUI* ui, VulkanContext* vk, const char* font_path);
void clay_ui_begin(ClayUI* ui, Vector2 mouse, b32 mouse_down, Vector2 wheel, f32 frame_seconds);
void clay_ui_draw(ClayUI* ui, VulkanContext* vk);
void clay_ui_destroy(ClayUI* ui, VulkanContext* vk);

// A Clay_String for a C string. The characters must stay alive until clay_ui_draw().
Clay_String clay_ui_string(const char* chars);
