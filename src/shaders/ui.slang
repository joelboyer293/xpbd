#include "shared.h"

struct UiVertexOutput {
    float4                 position      : SV_Position;
    float2                 local         : LOCAL;    // pixels from the quad's top-left
    float2                 uv            : TEXCOORD; // font atlas pixels
    nointerpolation float2 size          : SIZE;
    nointerpolation float4 color         : COLOR;
    nointerpolation float4 corner_radius : RADIUS;
    nointerpolation uint   textured      : TEXTURED;
};

// Two triangles making a quad, 0..1
static const float2 UI_CORNERS[6] = {
    float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0),
    float2(0.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0),
};

[shader("vertex")]
UiVertexOutput ui_vertex(uint vertex_id : SV_VertexID, uniform DrawUiArgs args) {
    UiQuad* quad   = args.quads + vertex_id / 6;
    float2  corner = UI_CORNERS[vertex_id % 6];
    float2  pixel  = quad->pos + corner * quad->size;

    // Window pixels (Y down) to clip space (Y up, see vk_begin_rendering)
    float2 ndc = float2(pixel.x / args.screen_size.x * 2.0 - 1.0,
                        1.0 - pixel.y / args.screen_size.y * 2.0);

    UiVertexOutput output;
    output.position      = float4(ndc, 0.0, 1.0);
    output.local         = corner * quad->size;
    output.uv            = lerp(quad->uv_min, quad->uv_max, corner);
    output.size          = quad->size;
    output.color         = quad->color;
    output.corner_radius = quad->corner_radius;
    output.textured      = quad->textured;
    return output;
}

float atlas_texel(DrawUiArgs args, int2 p) {
    p = clamp(p, int2(0), int2(int(args.atlas_width) - 1));
    uint i    = uint(p.y) * args.atlas_width + uint(p.x);
    uint word = args.atlas[i / 4];
    return float((word >> ((i % 4) * 8)) & 0xFF) / 255.0;
}

// Bilinear filtering by hand: the atlas is plain memory, there is no sampler.
float sample_atlas(DrawUiArgs args, float2 uv) {
    float2 p = uv - 0.5; // texel centers
    int2   i = int2(floor(p));
    float2 f = p - floor(p);
    float top    = lerp(atlas_texel(args, i),              atlas_texel(args, i + int2(1, 0)), f.x);
    float bottom = lerp(atlas_texel(args, i + int2(0, 1)), atlas_texel(args, i + int2(1, 1)), f.x);
    return lerp(top, bottom, f.y);
}

// Distance from `local` to the edge of a rounded box: negative inside.
float rounded_box_distance(float2 local, float2 size, float4 corner_radius) {
    float2 half_size = size * 0.5;
    float2 p = local - half_size; // from the center, Y down

    float r = p.x < 0.0 ? (p.y < 0.0 ? corner_radius.x : corner_radius.z)  // top-left, bottom-left
                        : (p.y < 0.0 ? corner_radius.y : corner_radius.w); // top-right, bottom-right
    r = min(r, min(half_size.x, half_size.y));

    float2 q = abs(p) - half_size + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

[shader("fragment")]
float4 ui_fragment(UiVertexOutput input, uniform DrawUiArgs args) : SV_Target {
    float alpha = input.color.a;
    if (input.textured != 0) {
        alpha *= sample_atlas(args, input.uv);
    } else {
        // Coverage of the pixel by the rounded box, which anti-aliases the edges
        alpha *= saturate(0.5 - rounded_box_distance(input.local, input.size, input.corner_radius));
    }
    return float4(input.color.rgb, alpha);
}
