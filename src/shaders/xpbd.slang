#include "shared.h"

[shader("compute")]
[numthreads(DEFAULT_GROUP_SIZE, 1, 1)]
void xpbd_predict(uint3 thread_id : SV_DispatchThreadID, uniform XPBDPredictArgs args) {
    uint i = thread_id.x;
    if (i >= args.particle_count) {
        return;
    }

    Particle* particle = args.particles + i;
    if (particle->w == 0.0) {
        return; // fixed particle
    }
    
    particle->prev_pos = particle->pos;
    particle->vel     += args.gravity  * args.dt;
    particle->pos     += particle->vel * args.dt;
}

[shader("compute")]
[numthreads(DEFAULT_GROUP_SIZE, 1, 1)]
void xpbd_solve(uint3 thread_id: SV_DispatchThreadID, uniform XPBDSolveArgs args) {
    uint i = thread_id.x;
    if (i >= args.constraint_count) {
        return;
    }

    DistanceConstraint *constraint = args.constraints + args.constraint_start + i;;
    Particle *p1 = args.particles + constraint->p1;
    Particle *p2 = args.particles + constraint->p2;

    f32 w_sum = p1->w + p2->w;
    if (w_sum == 0.0f) {
        return; // Two fixed particles
    }

    Vector3 pos_diff = p2->pos - p1->pos;
    f32 distance = length(pos_diff);
    f32 C = distance - constraint->rest_distance;
    Vector3 n = normalize(pos_diff);

    f32 compliance = constraint->compliance;
    f32 a = compliance / (args.dt * args.dt);
    f32 dl = -C / (w_sum + a);

    Vector3 delta1 = n * -p1->w * dl;
    Vector3 delta2 = n *  p2->w * dl;

    p1->pos = p1->pos + delta1;
    p2->pos = p2->pos + delta2;
}

[shader("compute")]
[numthreads(DEFAULT_GROUP_SIZE, 1, 1)]
void xpbd_update(uint3 thread_id: SV_DispatchThreadID, uniform XPBDUpdateArgs args) {
    uint i = thread_id.x;
    if (i >= args.particle_count) {
        return;
    }

    Particle* particle = args.particles + i;
    float3    pos_diff = particle->pos - particle->prev_pos;
    particle->vel = (1.0 / args.dt) * pos_diff;
}