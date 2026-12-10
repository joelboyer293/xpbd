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

//////////////////////////////////
// Libraries
#include <raylib.h>
#include <raymath.h>
#include <vulkan/vulkan.h>

//////////////////////////////////
// Single-header file libraries
#define RAYGUI_IMPLEMENTATION
#include <raygui/raygui.h>

#define CPROFILER_IMPLEMENTATION
#include <cprofiler/cprofiler.h>

//////////////////////////////////
// Project headers
#include <base/base.h>
#include <gpu/gpu.h>
#include <shaders/shared.h>

//////////////////////////////////
// Project source
#include <base/base.c>
#include <gpu/gpu.c>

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
    f32 compliance;
    ClothFlags flags;
} ClothParameters;

static const Vector3 gravity = { 0.0f, -9.81f, 0.0f };

// Unsafe: Can go past array bounds. Assumes pointer is array start
u32 create_cloth(Particle* particles, DistanceConstraint* constraints, ClothParameters params, s64* group_indices) { 
    CPROFILE("Create Cloth");

    u32 width        = params.width;
    u32 height       = params.height;
    f32 spacing      = params.spacing;
    f32 compliance   = params.compliance;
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
                    .rest_distance = spacing, .compliance = compliance, .lambda = 0.0f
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
                    .rest_distance = spacing, .compliance = compliance, .lambda = 0.0f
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
                    .rest_distance = shear_distance, .compliance = compliance, .lambda = 0.0f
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
                    .rest_distance = shear_distance, .compliance = compliance, .lambda = 0.0f
                };
            }
        }
    }

    return n_constraints;
}

int main(void) {

    cprofiler_create(200000);

    VulkanContext vk = {0};
    vk_create_instance(&vk);
    vk_pick_physical_device(&vk);
    vk_create_device(&vk);
    vk_create_arenas(&vk);
    vk_create_pipeline_layout(&vk);
    vk_create_commands(&vk);

    VkPipeline predict_pipeline = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_predict");
    VkPipeline solve_pipeline   = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_solve");
    VkPipeline update_pipeline  = vk_create_compute_pipeline(&vk, "build/shaders/xpbd.spv", "xpbd_update");

    InitWindow(1080, 720, "XPBD");
    SetTargetFPS(60);
    Camera camera = {
        .position   = { 0.0f, 3.0f, 17.5f },
        .target     = { 0.0f, 3.0f,  0.0f },
        .up         = { 0.0f, 1.0f,  0.0f },
        .fovy       = 45.0f,
        .projection = CAMERA_PERSPECTIVE,
    };
    
    const u32 width = 20;
    const u32 height = 20;
    const u32 n_particles = width * height;

    // Changeable in GUI
    f32 dynamic_compliance = 0.01f;
    u32 dynamic_steps      = 5;
    f32 dynamic_timescale  = 2.0f;

    GpuPtr particles_gpu = gpu_malloc(&vk, n_particles * sizeof(Particle), 16, GPU_MEM_READBACK);
    Particle* particles  = particles_gpu.cpu;

    GpuPtr constraints_gpu = gpu_malloc(&vk, n_particles*4 * sizeof(DistanceConstraint), 16, GPU_MEM_READBACK);
    DistanceConstraint* constraints = constraints_gpu.cpu;

    ClothParameters params = { 
        .width   = width, 
        .height  = height, 
        .spacing = 2.0f, 
        .compliance = dynamic_compliance, 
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
    
    Color color_buffer[n_particles];
    for (u32 i = 0; i < n_particles; i++) {
        color_buffer[i] = RED;
    }

    // Anchor top 2 corners
    color_buffer[0]       = BLUE; particles[0].w        = 0;
    color_buffer[width-1] = BLUE; particles[width-1].w  = 0;  

    f64 prev_time = GetTime();

    while (!WindowShouldClose()) {
        CPROFILER_FRAME_START();
        CPROFILE("While loop");

        f64 time = GetTime();
        f64 dt = (f64)dynamic_timescale * (time - prev_time) / dynamic_steps;
        prev_time = time;
        if (dt == 0) { 
            goto xpbd_end; // Time stopped: Skip simulation
        }

        { 
        CPROFILE("XPBD");
        vk_begin(&vk);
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
        }
        vk_wait(&vk, vk_submit(&vk));
        }   
        xpbd_end:

        // Anchoring particles
        if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { goto ray_collision_end; }
        Ray ray = GetScreenToWorldRay(GetMousePosition(), camera);
        for (u32 p = 0; p < n_particles; p++) {
            RayCollision collision = GetRayCollisionSphere(ray, particles[p].pos, 0.25f);
            if (collision.hit) {
                particles[p].w = FLIPPED(particles[p].w);
                color_buffer[p] = particles[p].w == 0 ? BLUE : RED;
                goto ray_collision_end;
            }
        }
        ray_collision_end:

        // Camera panning
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {   
            Vector2 mouse_delta = GetMouseDelta();
            camera.position.x  -= 0.02f * mouse_delta.x;
            camera.position.y  += 0.02f * mouse_delta.y;
            camera.target.x    -= 0.02f * mouse_delta.x;
            camera.target.y    += 0.02f * mouse_delta.y;
        }
        
        // Camera zoom
        float wheel_move   = GetMouseWheelMove();
        camera.position.z -= 2.0f * wheel_move;

        // Dynamic settings
        char dynamic_compliance_str[128];
        sprintf(dynamic_compliance_str, "Compliance: %f", (f64)dynamic_compliance);
        DrawText(dynamic_compliance_str, 10, 50, 20, BLACK);
        GuiSlider((Rectangle){10,70,250,25}, "0", "0.35", &dynamic_compliance, 0, 0.35f);
        for (u32 c = 0; c < n_constraints; c++) {
            constraints[c].compliance = dynamic_compliance;
        }
        //
        char dynamic_step_str[128];
        f32 float_step = (f32)(dynamic_steps);
        sprintf(dynamic_step_str, "Step per frame: %u", dynamic_steps);
        DrawText(dynamic_step_str, 10, 105, 20, BLACK);
        GuiSlider((Rectangle){10,125,250,25}, "0", "25", &float_step, 0, 25.0f);
        dynamic_steps = (u32)(float_step + 0.5f);
        //
        char dynamic_timescale_str[128];
        sprintf(dynamic_timescale_str, "Timescale: %f", (f64)dynamic_timescale);
        DrawText(dynamic_timescale_str, 10, 150, 20, BLACK);
        GuiSlider((Rectangle){10,175,250,25}, "0", "5", &dynamic_timescale, 0, 5.0f);
        
        CProfilerNode* call_tree = cprofiler_get_call_tree();
        char* call_tree_str = cprofiler_get_call_tree_str(call_tree);

        BeginDrawing();
            ClearBackground(RAYWHITE);
            DrawFPS(5, 5);

            char n_particles_str[128];
            sprintf(n_particles_str, "Particles: %u", n_particles);
            DrawText(n_particles_str, 100, 5, 20, GRAY);

            char n_constraints_str[128];
            sprintf(n_constraints_str, "Constraints: %u", n_constraints);
            DrawText(n_constraints_str, 250, 5, 20, GRAY);

            char estimated_memory_str[128];
            f32 estimated_memory = (f32)((n_constraints * sizeof(DistanceConstraint)) + (n_particles * sizeof(Particle)));
            f32 estimated_memory_kb = estimated_memory / 1024.0f;
            sprintf(estimated_memory_str, "Estimated memory: %f KB", (f64)estimated_memory_kb);
            DrawText(estimated_memory_str, 450, 5, 20, GRAY);
            
            DrawText(call_tree_str, 5, 200, 16, GRAY); 

            BeginMode3D(camera);
                for (u32 p = 0; p < n_particles; p++) {
                    DrawSphereWires(particles[p].pos, 0.25f, 3, 3, color_buffer[p]); 
                }
                for (u32 c = 0; c < n_constraints; c++) {
                    Particle* p1 = &particles[constraints[c].p1];
                    Particle* p2 = &particles[constraints[c].p2];
                    DrawLine3D(p1->pos, p2->pos, GREEN);
                }
            EndMode3D();
        EndDrawing(); 
    }
    
    cprofiler_destroy();
    CloseWindow();

    vk_destroy_pipeline(&vk, predict_pipeline);
    vk_destroy_pipeline(&vk, solve_pipeline);
    vk_destroy_pipeline(&vk, update_pipeline);

    vk_destroy(&vk);
}