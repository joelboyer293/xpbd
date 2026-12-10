#include "shared.h"

static const float4 GREEN = float4(  0.0 / 255.0, 228.0 / 255.0,  48.0 / 255.0, 1.0);
static const float4 RED   = float4(230.0 / 255.0,  41.0 / 255.0,  55.0 / 255.0, 1.0);
static const float4 BLUE  = float4(  0.0 / 255.0, 121.0 / 255.0, 241.0 / 255.0, 1.0);

struct VertexOutput {
    float4 position : SV_Position;
    float4 color    : COLOR;
    float2 corner   : TEXCOORD; // -1..1 across a particle's square
};

[shader("vertex")]
VertexOutput constraints_vertex(uint vertex_id : SV_VertexID, uniform DrawConstraintsArgs args) {
    DistanceConstraint* constraint = args.constraints + vertex_id / 2;
    u32 p = (vertex_id % 2 == 0) ? constraint->p1 : constraint->p2;

    VertexOutput out;
    out.position = mul(args.view_proj, float4(args.particles[p].pos, 1.0));
    out.color    = GREEN;
    out.corner   = float2(0.0);
    return out;
}

[shader("fragment")]
float4 constraints_fragment(VertexOutput in) : SV_Target {
    return in.color;
}

// Two triangles making a square
static const float2 CORNERS[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0,  1.0), float2(-1.0, 1.0),
};

[shader("vertex")]
VertexOutput particles_vertex(uint vertex_id : SV_VertexID, uniform DrawParticlesArgs args) {
    Particle* particle = args.particles + vertex_id / 6;
    float2    corner   = CORNERS[vertex_id % 6];
    Vector3   offset   = (corner.x * args.camera_right + corner.y * args.camera_up) * args.radius;

    VertexOutput out;
    out.position = mul(args.view_proj, float4(particle->pos + offset, 1.0));
    out.color    = particle->w == 0.0 ? BLUE : RED; // fixed particles are blue
    out.corner   = corner;
    return out;
}

[shader("fragment")]
float4 particles_fragment(VertexOutput in) : SV_Target {
    if (dot(in.corner, in.corner) > 1.0) {
        discard;
    }
    return in.color;
}
