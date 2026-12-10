/*
    XPBD demo program solving distance constraints for an infinitely stiff cloth.
    - Currently there is no bending constraint and no self-collision
    - dl is delta lambda
*/
#define _POSIX_C_SOURCE 199309L

//////////////////////////////////
// Standard library
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

//////////////////////////////////
// Libraries
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

//////////////////////////////////
// Single-header file libraries
#define RAYMATH_STATIC_INLINE // header-only, without libraylib
#include <raymath.h>

#define CLAY_IMPLEMENTATION
#include <clay/clay.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_truetype.h>

#define CPROFILER_IMPLEMENTATION
#include <cprofiler/cprofiler.h>

//////////////////////////////////
// Project headers
#include <base/base.h>
#include <gpu/gpu.h>
#include <shaders/shared.h>
#include <ui/ui.h>

//////////////////////////////////
// Project source
#include <base/base.c>
#include <gpu/gpu.c>
#include <ui/ui.c>

typedef struct {
    u8 stretch : 1;
    u8 shear   : 1;
    u8 bend    : 1;
} ClothFlags;

#define N_CONSTRAINT_GROUPS 8

typedef struct  {
    u32 width;
    u32 height; 
    f32 spacing; 
    ClothFlags flags;
} ClothParameters;

static const Vector3 gravity = { 0.0f, -9.81f, 0.0f };

typedef struct {
    Vector3 position;
    Vector3 target;
    Vector3 up;
    f32     fovy; // degrees
} Camera;

// Projection for Vulkan's clip space: depth goes 0 (near) to 1 (far).
// Y stays up because vk_begin_rendering() flips the viewport.
Matrix perspective(f32 fovy_degrees, f32 aspect, f32 near, f32 far) {
    f32 f = 1.0f / tanf(fovy_degrees * DEG2RAD * 0.5f);
    Matrix m = {0};
    m.m0  = f / aspect;
    m.m5  = f;
    m.m10 = far / (near - far);
    m.m14 = near * far / (near - far);
    m.m11 = -1.0f;
    return m;
}

// Unsafe: Can go past array bounds. Assumes pointer is array start
u32 create_cloth(Particle* particles, DistanceConstraint* constraints, ClothParameters params, s64* group_indices) { 
    CPROFILE("Create Cloth");

    u32 width        = params.width;
    u32 height       = params.height;
    f32 spacing      = params.spacing;
    ClothFlags flags = params.flags;

    float shear_distance = sqrtf(spacing*spacing + spacing*spacing); 
    u32 n_constraints = 0;
    const u32 n_particles  = width * height;
    u32 group_indices_index = 0;

    for (u32 h = 0; h < height; h++) {
        for (u32 w = 0; w < width; w++) {
            f32 x = -(f32)w * spacing;
            f32 y = -(f32)h * spacing;

            // Temporary offset
            y += 5;
            x += 5;

            *particles = (Particle) {
                .prev_pos = { x, y, 0.0f },
                .pos = { x, y, 0.0f }, 
                .w = 10.0f
            };
            particles++;
        }
    }
    
    // Horizontal stretch
    for (u32 parity = 0; parity < 2; parity++) {
        group_indices[group_indices_index++] = n_constraints;
        for (u32 i = 0; (flags.stretch) && (i < n_particles); i++) {
            if ((i % width != width - 1) && ((i % width) % 2 == parity)) {
                constraints[n_constraints++] = (DistanceConstraint) {
                    .p1 = i, .p2 = i + 1,
                    .rest_distance = spacing, .lambda = 0.0f
                };
            }
        }
    }

    // Vertical stretch
    for (u32 parity = 0; parity < 2; parity++) {
        group_indices[group_indices_index++] = n_constraints;
        for (u32 i = 0; (flags.stretch) && (i < n_particles); i++) {
            if ((i + width < n_particles) && ((i / width) % 2 == parity)) {
                constraints[n_constraints++] = (DistanceConstraint) {
                    .p1 = i, .p2 = i + width,
                    .rest_distance = spacing, .lambda = 0.0f
                };
            }
        }
    }

    // Shear #1
    for (u32 parity = 0; parity < 2; parity++) {
        group_indices[group_indices_index++] = n_constraints;
        for (u32 i = 0; (flags.shear) && (i < n_particles); i++) {
            if ((i % width != width - 1) && (i + width < n_particles) && ((i / width) % 2 == parity)) {
                constraints[n_constraints++] = (DistanceConstraint) {
                    .p1 = i, .p2 = i + 1 + width,
                    .rest_distance = shear_distance, .lambda = 0.0f
                };
            }
        }
    }

    // Shear #2
    for (u32 parity = 0; parity < 2; parity++) {
        group_indices[group_indices_index++] = n_constraints;
        for (u32 i = 0; (flags.shear) && (i < n_particles); i++) {
            if ((i % width != 0) && (i + width < n_particles) && ((i / width) % 2 == parity)) {
                constraints[n_constraints++] = (DistanceConstraint) {
                    .p1 = i, .p2 = i - 1 + width,
                    .rest_distance = shear_distance, .lambda = 0.0f
                };
            }
        }
    }

    return n_constraints;
}

int main(void) {

    cprofiler_create(200000);

    const u32 window_width  = 1920;
    const u32 window_height = 1080;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        exit(1);
    }
    SDL_Window* window = SDL_CreateWindow("XPBD", (int)window_width, (int)window_height, SDL_WINDOW_VULKAN);
    if (!window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        exit(1);
    }

    VulkanContext vk = {0};
    u32 instance_extension_count;
    const char* const* instance_extensions = SDL_Vulkan_GetInstanceExtensions(&instance_extension_count);
    vk_create_instance(&vk, instance_extensions, instance_extension_count);
    if (!SDL_Vulkan_CreateSurface(window, vk.instance, NULL, &vk.surface)) {
        fprintf(stderr, "SDL_Vulkan_CreateSurface: %s\n", SDL_GetError());
        exit(1);
    }
    vk_pick_physical_device(&vk);
    vk_create_device(&vk);
    vk_create_arenas(&vk);
    vk_create_pipeline_layout(&vk);
    vk_create_commands(&vk);
    int pixel_width, pixel_height;
    SDL_GetWindowSizeInPixels(window, &pixel_width, &pixel_height);
    vk_create_swapchain(&vk, (u32)pixel_width, (u32)pixel_height);

    VkPipeline predict_pipeline     = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_predict");
    VkPipeline solve_pipeline       = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_solve");
    VkPipeline update_pipeline      = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_update");
    VkPipeline constraints_pipeline = vk_create_graphics_pipeline(&vk, "build/shaders/render.spv", "constraints_vertex",
                                                                  "constraints_fragment", VK_PRIMITIVE_TOPOLOGY_LINE_LIST, 1, 0);
    VkPipeline particles_pipeline   = vk_create_graphics_pipeline(&vk, "build/shaders/render.spv", "particles_vertex",
                                                                  "particles_fragment", VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 1, 0);

    Ui ui;
    ui_create(&ui, &vk, "assets/fonts/DejaVuSans.ttf");

    Camera camera = {
        .position = { 0.0f, 3.0f, 17.5f },
        .target   = { 0.0f, 3.0f,  0.0f },
        .up       = { 0.0f, 1.0f,  0.0f },
        .fovy     = 45.0f,
    };
    
    const u32 width = 100;
    const u32 height = 100;
    const u32 n_particles = width * height;

    // Changeable in GUI (once there is one)
    f32 dynamic_compliance = 0.01f;
    u32 dynamic_steps      = 5;
    f32 dynamic_timescale  = 2.0f;

    GpuPtr particles_gpu = gpu_malloc(&vk, n_particles * sizeof(Particle), 16, GPU_MEM_DEFAULT);
    Particle* particles  = particles_gpu.cpu;

    GpuPtr constraints_gpu = gpu_malloc(&vk, n_particles*4 * sizeof(DistanceConstraint), 16, GPU_MEM_DEFAULT);
    DistanceConstraint* constraints = constraints_gpu.cpu;

    ClothParameters params = { 
        .width   = width, 
        .height  = height, 
        .spacing = 2.0f, 
        .flags = {.stretch=1, .shear=1, .bend=0} 
    };

    s64 group_indices[N_CONSTRAINT_GROUPS] = {0};
    const u32 n_constraints = create_cloth(particles, constraints, params, group_indices);
    for (int ind = 0; ind < N_CONSTRAINT_GROUPS; ind++) {
        printf("group indices: %ld \n", group_indices[ind]) ;
    }

    // Rotate the cloth
    for (u32 p = 0; p < n_particles; p++) {
        Particle* particle = &particles[p]; 
        particle->pos = Vector3RotateByAxisAngle(particle->pos, (Vector3){1, 0, 0}, 1.0f);
        particle->prev_pos = particle->pos;
    }

    // Anchor top 2 corners
    particles[0].w       = 0;
    particles[width-1].w = 0;

    f64 prev_time = (f64)SDL_GetTicksNS() / 1e9;

    // Stats shown in the UI, refreshed every second
    f64  stats_time   = prev_time;
    u32  stats_frames = 0;
    char fps_str[64]         = "";
    char particles_str[64];
    char constraints_str[64];
    snprintf(particles_str,   sizeof(particles_str),   "%u particles",   n_particles);
    snprintf(constraints_str, sizeof(constraints_str), "%u constraints", n_constraints);

    b32 running = 1;
    while (running) {
        CPROFILER_FRAME_START();
        CPROFILE("While loop");

        Vector2 wheel = {0};
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) running = 0;
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) running = 0;
            if (event.type == SDL_EVENT_MOUSE_WHEEL) {
                wheel.x += event.wheel.x;
                wheel.y += event.wheel.y;
            }
        }
        Vector2 mouse;
        b32 mouse_down = (SDL_GetMouseState(&mouse.x, &mouse.y) & SDL_BUTTON_LMASK) != 0;

        f64 time          = (f64)SDL_GetTicksNS() / 1e9;
        f64 frame_seconds = time - prev_time;
        f64 dt            = (f64)dynamic_timescale * frame_seconds / dynamic_steps;
        prev_time = time;

        // Waits for the previous frame's GPU work, which ran while we did the CPU work above.
        vk_begin(&vk);

        if (dt != 0) { 
        CPROFILE("XPBD");
        for (u32 s = 0; s < dynamic_steps; s++) {      
            // Predict
            XPBDPredictArgs predict_args = {
                .particles = particles_gpu.gpu,
                .gravity   = gravity,
                .dt        = (f32)dt,
                .particle_count     = n_particles,
            };
            u32 predict_groups = (n_particles + DEFAULT_GROUP_SIZE - 1) / DEFAULT_GROUP_SIZE;
            vk_dispatch(&vk, predict_pipeline, &predict_args, sizeof(predict_args), predict_groups);
            vk_barrier(&vk, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

            // Solve distance constraints, one group at a time
            for (u32 g = 0; g < N_CONSTRAINT_GROUPS; g++) {
                u32 group_count;
                if (g == N_CONSTRAINT_GROUPS - 1) {
                    group_count = n_constraints - group_indices[g];
                }
                else {
                    group_count = group_indices[g+1] - group_indices[g];
                }
                XPBDSolveArgs solve_args = {
                    .particles   = particles_gpu.gpu,
                    .constraints = constraints_gpu.gpu,
                    .constraint_start = group_indices[g],
                    .constraint_count = group_count,
                    .dt = (f32)dt,
                    .compliance = dynamic_compliance,
                };
                if (group_count == 0) { continue; }
                u32 solve_groups = (group_count + DEFAULT_GROUP_SIZE - 1) / DEFAULT_GROUP_SIZE;
                vk_dispatch(&vk, solve_pipeline, &solve_args, sizeof(solve_args), solve_groups);
                vk_barrier(&vk, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            }
            
            // Update velocities
            XPBDUpdateArgs update_args = {
                .particles = particles_gpu.gpu,
                .dt        = (f32)dt,
                .particle_count     = n_particles,
            };
            u32 update_groups = (n_particles + DEFAULT_GROUP_SIZE - 1) / DEFAULT_GROUP_SIZE;
            vk_dispatch(&vk, update_pipeline, &update_args, sizeof(update_args), update_groups);
            vk_barrier(&vk, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);          
        } // for steps
        }

        // Nothing to show while minimised, and the swapchain may have a size of 0
        if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) {
        CPROFILE("Drawing");
        vk_barrier(&vk, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

        f32 aspect = (f32)vk.swapchain_extent.width / (f32)vk.swapchain_extent.height;
        Matrix view      = MatrixLookAt(camera.position, camera.target, camera.up);
        Matrix view_proj = MatrixMultiply(view, perspective(camera.fovy, aspect, 0.1f, 1000.0f)); // projection * view

        const f32 clear_color[4] = { 245.0f / 255.0f, 245.0f / 255.0f, 245.0f / 255.0f, 1.0f };
        vk_begin_rendering(&vk, clear_color);

            DrawConstraintsArgs constraints_args = {
                .view_proj   = view_proj,
                .particles   = particles_gpu.gpu,
                .constraints = constraints_gpu.gpu,
            };
            vk_draw(&vk, constraints_pipeline, &constraints_args, sizeof(constraints_args), 2 * n_constraints);

            DrawParticlesArgs particles_args = {
                .view_proj    = view_proj,
                .particles    = particles_gpu.gpu,
                .camera_right = { view.m0, view.m4, view.m8 }, // first row of the view matrix
                .camera_up    = { view.m1, view.m5, view.m9 }, // second row
                .radius       = 0.25f,
            };
            vk_draw(&vk, particles_pipeline, &particles_args, sizeof(particles_args), 6 * n_particles);

        vk_end_rendering(&vk);

        ui_begin(&ui, mouse, mouse_down, wheel, (f32)frame_seconds);
        CLAY({ .layout = { .padding = CLAY_PADDING_ALL(10) } }) {
            CLAY({
                .id              = CLAY_ID("Stats"),
                .layout          = { .padding = CLAY_PADDING_ALL(12), .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM },
                .backgroundColor = Clay_Hovered() ? (Clay_Color){ 220, 230, 255, 230 } : (Clay_Color){ 255, 255, 255, 230 },
                .cornerRadius    = CLAY_CORNER_RADIUS(8),
            }) {
                Clay_TextElementConfig* text = CLAY_TEXT_CONFIG({ .fontSize = 20, .textColor = { 80, 80, 80, 255 } });
                CLAY_TEXT(ui_string(fps_str),         text);
                CLAY_TEXT(ui_string(particles_str),   text);
                CLAY_TEXT(ui_string(constraints_str), text);
            }
        }

        vk_begin_rendering(&vk, NULL);
            ui_draw(&ui, &vk);
        vk_end_rendering(&vk);
        }

        vk_submit(&vk);

        stats_frames++;
        if (time - stats_time >= 1.0) {
            f64 fps = stats_frames / (time - stats_time);
            snprintf(fps_str, sizeof(fps_str), "%.0f FPS (%.2f ms)", fps, 1000.0 / fps);
            stats_time   = time;
            stats_frames = 0;
        }
    }
    
    cprofiler_destroy();

    vk_destroy_pipeline(&vk, predict_pipeline);
    vk_destroy_pipeline(&vk, solve_pipeline);
    vk_destroy_pipeline(&vk, update_pipeline);
    vk_destroy_pipeline(&vk, constraints_pipeline);
    vk_destroy_pipeline(&vk, particles_pipeline);
    ui_destroy(&ui, &vk);

    vk_destroy(&vk);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
