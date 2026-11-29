/*
    XPBD demo program solving distance constraints for an infinitely stiff cloth
    Note: Lambda is also referred to as "l"
*/

#include <raylib.h>
#include <raymath.h>
#include <stdint.h>

#define ARR_LEN(arr) ( sizeof(arr) / sizeof(arr[0]) )
#define FLIPPED(boolean) ( (boolean) ? 0 : 1 )

typedef uint32_t b32;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t  s32;
typedef int64_t  s64;
typedef float    f32;
typedef double   f64;

typedef struct {
    u32   p1;
    u32   p2;
    float rest_distance;
    float compliance;
    float lambda;
} DistanceConstraint;

typedef struct {
    Vector3 prev_pos;
    Vector3 pos;
    Vector3 vel;
    float   w; // Inverse mass
} Particle;

static const Vector3 gravity = { 0.0f, -9.81f, 0.0f };

int main(void) {

    InitWindow(1080, 720, "XPBD");
    SetTargetFPS(60);
    Camera camera = {
        .position   = { 0.0f, 3.0f, 12.5f },
        .target     = { 0.0f, 3.0f,  0.0f },
        .up         = { 0.0f, 1.0f,  0.0f },
        .fovy       = 45.0f,
        .projection = CAMERA_PERSPECTIVE,
    };
    
    Particle particles[] = {
        { .prev_pos = { 0.0f, 5.0f, 0.0f }, .pos = { 0.0f, 5.0f, 0.0f }, .w = 0.0f }, // Fixed anchor
        { .prev_pos = { 2.0f, 5.0f, 0.0f }, .pos = { 2.0f, 5.0f, 0.0f }, .w = 1.0f },
        { .prev_pos = { 2.0f, 3.0f, 0.0f }, .pos = { 2.0f, 3.0f, 0.0f }, .w = 1.0f },
        { .prev_pos = { 0.0f, 3.0f, 0.0f }, .pos = { 0.0f, 3.0f, 0.0f }, .w = 1.0f },
    };
    const u32 n_particles = ARR_LEN(particles);

    Color color_buffer[] = {BLUE, RED, RED, RED};

    DistanceConstraint distance_constraints[] = {
        { .p1 = 0, .p2 = 1, .rest_distance = 2.0f, .compliance = 0.0f, .lambda = 0.0f },
        { .p1 = 1, .p2 = 2, .rest_distance = 2.0f, .compliance = 0.0f, .lambda = 0.0f },
        { .p1 = 2, .p2 = 3, .rest_distance = 2.0f, .compliance = 0.0f, .lambda = 0.0f },
        { .p1 = 3, .p2 = 0, .rest_distance = 2.0f, .compliance = 0.0f, .lambda = 0.0f },
    };
    const u32 n_constraints = ARR_LEN(distance_constraints);

    const u32 n_steps = 10;
    f64 prev_time = GetTime();

    while (!WindowShouldClose()) {
        f64 time = GetTime();
        f64 dt = (time - prev_time) / n_steps;
        prev_time = time;

        for (u32 s = 0; s < n_steps; s++) {

            
            /* Predict positions
               vel_n <-- vel_(n-1) + acc_(n-1)*dt  
               pos_n <-- pos_(n-1) + vel_n*dt     */
            for (u32 p = 0; p < n_particles; p++) {     
                Particle* particle = &particles[p];
                if (particle->w == 0.0f) { // Skip fixed particles
                    continue;
                } 
                particle->prev_pos = particle->pos;
                particle->vel      = Vector3Add(particle->vel, Vector3Scale(gravity, (f32)dt));
                particle->pos      = Vector3Add(particle->pos, Vector3Scale(particle->vel, (f32)dt));
            }       

            // Solve distance constraints
            for (u32 c = 0; c < n_constraints; c++) {
                DistanceConstraint* constraint = &distance_constraints[c];
                Particle* p1 = &particles[constraint->p1];
                Particle* p2 = &particles[constraint->p2];

                f32 w_sum = p1->w + p2->w;
                if (w_sum == 0.0f) { continue; } // Two fixed particles

                Vector3 diff = Vector3Subtract(p2->pos, p1->pos); 
                f32 distance = Vector3Length(diff);
                f32 C = distance - constraint->rest_distance;
                Vector3 n = Vector3Normalize(diff);

                f32 dl = -C / w_sum;
                Vector3 delta1 = Vector3Scale(n, -p1->w * dl);
                Vector3 delta2 = Vector3Scale(n,  p2->w * dl);

                p1->pos = Vector3Add(p1->pos, delta1);
                p2->pos = Vector3Add(p2->pos, delta2);
            }
            
            // Update velocities
            for (u32 p = 0; p < n_particles; p++) {
                Particle* particle = &particles[p];
                Vector3 diff = Vector3Subtract(particle->pos, particle->prev_pos);
                particles[p].vel = Vector3Scale(diff, (f32)(1.0/dt));
            }
        }

        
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

        BeginDrawing();
            ClearBackground(RAYWHITE);
            DrawFPS(5, 5);
            BeginMode3D(camera);
                for (u32 p = 0; p < n_particles; p++) {
                    DrawSphere(particles[p].pos, 0.25f, color_buffer[p]);
                }
            EndMode3D();
        EndDrawing();
    }
    
    CloseWindow();
}