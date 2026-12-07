#include "shared.h"

[shader("compute")]
[numthreads(DEFAULT_GROUP_SIZE, 1, 1)]
void xpbd_predict(uint3 thread_id : SV_DispatchThreadID, uniform XPBDPredictArgs args) {
    uint i = thread_id.x;
    if (i >= args.count) {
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
void xpbd_solve() {
    // TODO
}

[shader("compute")]
[numthreads(DEFAULT_GROUP_SIZE, 1, 1)]
void xpbd_update(uint3 thread_id: SV_DispatchThreadID, uniform XPBDUpdateArgs args) {
    uint i = thread_id.x;
    if (i >= args.count) {
        return;
    }

    Particle* particle = args.particles + i;
    float3    pos_diff = particle->pos - particle->prev_pos;
    particle->vel = (1.0 / args.dt) * pos_diff;
}