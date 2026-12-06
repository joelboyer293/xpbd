// Predict positions: one thread per particle.
//   vel <- vel + gravity * dt
//   pos <- pos + vel * dt
#include "shared.h"

[shader("compute")]
[numthreads(PREDICT_GROUP_SIZE, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID, uniform PredictArgs args) {
    uint i = tid.x;
    if (i >= args.count) {
        return; // the last group can have extra threads
    }

    Particle* p = args.particles + i;
    if (p->w == 0.0) {
        return; // fixed particle
    }
    p->prev_pos = p->pos;
    p->vel     += args.gravity * args.dt;
    p->pos     += p->vel * args.dt;
}
