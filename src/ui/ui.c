static void clay_ui_error(Clay_ErrorData error) {
    fprintf(stderr, "Clay: %.*s\n", error.errorText.length, error.errorText.chars);
}

static stbtt_bakedchar* clay_ui_glyph(ClayUI* ui, char c) {
    s32 i = (s32)c - UI_FIRST_CHAR;
    if (i < 0 || i >= UI_CHAR_COUNT) i = '?' - UI_FIRST_CHAR;
    return &ui->glyphs[i];
}

static f32 clay_ui_font_size(u16 font_size) {
    return font_size ? (f32)font_size : UI_FONT_PIXELS;
}

static Clay_Dimensions clay_ui_measure_text(Clay_StringSlice text, Clay_TextElementConfig* config, void* user_data) {
    ClayUI* ui    = user_data;
    f32 size  = clay_ui_font_size(config->fontSize);
    f32 scale = size / UI_FONT_PIXELS;

    f32 width = 0.0f;
    for (s32 i = 0; i < text.length; i++) {
        width += clay_ui_glyph(ui, text.chars[i])->xadvance * scale;
    }
    if (text.length > 1) width += (f32)config->letterSpacing * (f32)(text.length - 1);

    f32 height = config->lineHeight ? (f32)config->lineHeight : size;
    return (Clay_Dimensions){ width, height };
}

Clay_String clay_ui_string(const char* chars) {
    return (Clay_String){ .length = (s32)strlen(chars), .chars = chars };
}

void clay_ui_create(ClayUI* ui, VulkanContext* vk, const char* font_path) {
    *ui = (ClayUI){0};
    ui->screen = vk->swapchain_extent;

    // Read the font file
    FILE* file = fopen(font_path, "rb");
    if (!file) {
        fprintf(stderr, "Could not open %s\n", font_path);
        exit(1);
    }
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    u8* ttf = malloc((size_t)file_size);
    if (fread(ttf, 1, (size_t)file_size, file) != (size_t)file_size) {
        fprintf(stderr, "Could not read %s\n", font_path);
        exit(1);
    }
    fclose(file);

    // Bake the printable ASCII characters into one greyscale image.
    // Baked in CPU memory first: stb reads what it writes, and the CPU shouldn't read GPU_MEM_DEFAULT.
    u8* pixels = malloc(UI_ATLAS_SIZE * UI_ATLAS_SIZE);
    int baked = stbtt_BakeFontBitmap(ttf, 0, UI_FONT_PIXELS, pixels, UI_ATLAS_SIZE, UI_ATLAS_SIZE,
                                     UI_FIRST_CHAR, UI_CHAR_COUNT, ui->glyphs);
    if (baked <= 0) {
        fprintf(stderr, "Font atlas too small for %s at %.0f pixels\n", font_path, (f64)UI_FONT_PIXELS);
        exit(1);
    }
    ui->atlas = gpu_malloc(vk, UI_ATLAS_SIZE * UI_ATLAS_SIZE, 16, GPU_MEM_DEFAULT);
    memcpy(ui->atlas.cpu, pixels, UI_ATLAS_SIZE * UI_ATLAS_SIZE);
    free(pixels);

    stbtt_fontinfo font;
    stbtt_InitFont(&font, ttf, 0);
    int ascent, descent, line_gap;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &line_gap);
    ui->ascent = (f32)ascent * stbtt_ScaleForPixelHeight(&font, UI_FONT_PIXELS);
    free(ttf);

    ui->quads    = gpu_malloc(vk, UI_MAX_QUADS * sizeof(UiQuad), 16, GPU_MEM_DEFAULT);
    ui->pipeline = vk_create_graphics_pipeline(vk, "build/shaders/ui.spv", "ui_vertex", "ui_fragment",
                                               VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0, 1);

    u32 clay_memory_size = Clay_MinMemorySize();
    ui->clay_memory = malloc(clay_memory_size);
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(clay_memory_size, ui->clay_memory),
                    (Clay_Dimensions){ (f32)ui->screen.width, (f32)ui->screen.height },
                    (Clay_ErrorHandler){ .errorHandlerFunction = clay_ui_error });
    Clay_SetMeasureTextFunction(clay_ui_measure_text, ui);
}

// `wheel` is the mouse wheel movement since the last frame.
void clay_ui_begin(ClayUI* ui, Vector2 mouse, b32 mouse_down, Vector2 wheel, f32 frame_seconds) {
    (void)ui;
    Clay_SetPointerState((Clay_Vector2){ mouse.x, mouse.y }, mouse_down);
    Clay_UpdateScrollContainers(false, (Clay_Vector2){ wheel.x, wheel.y }, frame_seconds);
    Clay_BeginLayout();
}

// Following quads are clipped to `scissor`.
static void clay_ui_start_batch(ClayUI* ui, VkRect2D scissor) {
    UiBatch* last = ui->batch_count ? &ui->batches[ui->batch_count - 1] : NULL;
    if (last && last->quad_count == 0) {
        last->scissor = scissor; // nothing drawn with the previous one
        return;
    }
    if (ui->batch_count == UI_MAX_BATCHES) {
        fprintf(stderr, "ui: more than %d clip regions, the rest is clipped wrong\n", UI_MAX_BATCHES);
        return;
    }
    ui->batches[ui->batch_count++] = (UiBatch){ .first_quad = ui->quad_count, .scissor = scissor };
}

static void clay_ui_push_quad(ClayUI* ui, UiQuad quad) {
    if (ui->quad_count == UI_MAX_QUADS) return; // full: the rest of the UI isn't drawn
    UiQuad* quads = ui->quads.cpu;
    quads[ui->quad_count++] = quad;
    ui->batches[ui->batch_count - 1].quad_count++;
}

static Vector4 clay_ui_color(Clay_Color c) {
    return (Vector4){ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f };
}

static void clay_ui_push_rect(ClayUI* ui, f32 x, f32 y, f32 width, f32 height, Vector4 color, Clay_CornerRadius r) {
    if (width <= 0.0f || height <= 0.0f) return;
    clay_ui_push_quad(ui, (UiQuad){
        .pos           = { x, y },
        .size          = { width, height },
        .color         = color,
        .corner_radius = { r.topLeft, r.topRight, r.bottomLeft, r.bottomRight },
    });
}

static void clay_ui_push_text(ClayUI* ui, Clay_BoundingBox box, Clay_TextRenderData* text) {
    f32     size  = clay_ui_font_size(text->fontSize);
    f32     scale = size / UI_FONT_PIXELS;
    Vector4 color = clay_ui_color(text->textColor);

    // The font's line is centered in the box, glyphs sit on its baseline.
    f32 baseline = box.y + (box.height - size) * 0.5f + ui->ascent * scale;
    f32 x        = box.x;
    for (s32 i = 0; i < text->stringContents.length; i++) {
        stbtt_bakedchar* g = clay_ui_glyph(ui, text->stringContents.chars[i]);
        if (g->x1 > g->x0) { // spaces have no pixels
            clay_ui_push_quad(ui, (UiQuad){
                // Whole pixels keep unscaled text sharp
                .pos      = { floorf(x + g->xoff * scale + 0.5f), floorf(baseline + g->yoff * scale + 0.5f) },
                .size     = { (f32)(g->x1 - g->x0) * scale, (f32)(g->y1 - g->y0) * scale },
                .uv_min   = { g->x0, g->y0 },
                .uv_max   = { g->x1, g->y1 },
                .color    = color,
                .textured = 1,
            });
        }
        x += g->xadvance * scale + (f32)text->letterSpacing;
    }
}

// Clay's rectangle in window pixels, clamped to the window
static VkRect2D clay_ui_scissor(ClayUI* ui, Clay_BoundingBox box) {
    f32 x0 = CLAMP(box.x,              0.0f, (f32)ui->screen.width);
    f32 y0 = CLAMP(box.y,              0.0f, (f32)ui->screen.height);
    f32 x1 = CLAMP(box.x + box.width,  0.0f, (f32)ui->screen.width);
    f32 y1 = CLAMP(box.y + box.height, 0.0f, (f32)ui->screen.height);
    return (VkRect2D){
        .offset = { (s32)x0, (s32)y0 },
        .extent = { (u32)(x1 - x0), (u32)(y1 - y0) },
    };
}

// Ends the layout and draws it. Call between vk_begin_rendering() and vk_end_rendering().
void clay_ui_draw(ClayUI* ui, VulkanContext* vk) {
    Clay_RenderCommandArray commands = Clay_EndLayout();

    VkRect2D whole_window = { .extent = ui->screen };
    ui->quad_count  = 0;
    ui->batch_count = 0;
    clay_ui_start_batch(ui, whole_window);

    for (s32 i = 0; i < commands.length; i++) {
        Clay_RenderCommand* command = Clay_RenderCommandArray_Get(&commands, i);
        Clay_BoundingBox    box     = command->boundingBox;

        switch (command->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
            Clay_RectangleRenderData* rect = &command->renderData.rectangle;
            clay_ui_push_rect(ui, box.x, box.y, box.width, box.height, clay_ui_color(rect->backgroundColor), rect->cornerRadius);
        } break;

        case CLAY_RENDER_COMMAND_TYPE_BORDER: {
            Clay_BorderRenderData* border = &command->renderData.border;
            Vector4           color  = clay_ui_color(border->color);
            Clay_CornerRadius square = {0};
            f32 left   = border->width.left;
            f32 right  = border->width.right;
            f32 top    = border->width.top;
            f32 bottom = border->width.bottom;
            f32 side_height = box.height - top - bottom;
            clay_ui_push_rect(ui, box.x,                     box.y,                       box.width, top,         color, square);
            clay_ui_push_rect(ui, box.x,                     box.y + box.height - bottom, box.width, bottom,      color, square);
            clay_ui_push_rect(ui, box.x,                     box.y + top,                 left,      side_height, color, square);
            clay_ui_push_rect(ui, box.x + box.width - right, box.y + top,                 right,     side_height, color, square);
        } break;

        case CLAY_RENDER_COMMAND_TYPE_TEXT:
            clay_ui_push_text(ui, box, &command->renderData.text);
            break;

        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START:
            clay_ui_start_batch(ui, clay_ui_scissor(ui, box));
            break;

        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
            clay_ui_start_batch(ui, whole_window);
            break;

        default: // images and custom elements aren't drawn
            break;
        }
    }

    for (u32 b = 0; b < ui->batch_count; b++) {
        UiBatch* batch = &ui->batches[b];
        if (batch->quad_count == 0) continue;
        DrawUiArgs args = {
            .quads       = ui->quads.gpu + batch->first_quad * sizeof(UiQuad),
            .atlas       = ui->atlas.gpu,
            .screen_size = { (f32)ui->screen.width, (f32)ui->screen.height },
            .atlas_width = UI_ATLAS_SIZE,
        };
        vk_set_scissor(vk, batch->scissor);
        vk_draw(vk, ui->pipeline, &args, sizeof(args), 6 * batch->quad_count);
    }
    vk_set_scissor(vk, whole_window);
}

void clay_ui_destroy(ClayUI* ui, VulkanContext* vk) {
    vk_destroy_pipeline(vk, ui->pipeline);
    free(ui->clay_memory);
}
