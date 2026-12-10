#ifndef SHARED_H
#define SHARED_H

#ifdef __SLANG__
    #define GPU_PTR(T) T*  
    typedef float2   Vector2;
    typedef float3   Vector3;
    typedef float4   Vector4;
    typedef float4x4 Matrix; // row-major in memory (slangc -matrix-layout-row-major), like raymath's Matrix
    typedef uint   u32;
    typedef float  f32;
#else
    #define GPU_PTR(T) u64
#endif

typedef struct {
    Vector3 prev_pos;
    Vector3 pos;
    Vector3 vel;
    f32     w; // inverse mass, 0 = fixed
} Particle;

typedef struct {
    u32  p1;
    u32  p2;
    f32  rest_distance;
    f32  lambda;
} DistanceConstraint;

#define DEFAULT_GROUP_SIZE 64

typedef struct {
    GPU_PTR(Particle) particles;
    Vector3           gravity;
    f32               dt;
    u32               particle_count;
} XPBDPredictArgs;

typedef struct {
    GPU_PTR(Particle) particles;
    GPU_PTR(DistanceConstraint) constraints;
    u32 constraint_start;
    u32 constraint_count;
    f32 dt;
    f32 compliance;
} XPBDSolveArgs;

typedef struct {
    GPU_PTR(Particle) particles;
    f32               dt;
    u32               particle_count;
} XPBDUpdateArgs;

// Draws 2 vertices per constraint (LINE_LIST)
typedef struct {
    Matrix                      view_proj;
    GPU_PTR(Particle)           particles;
    GPU_PTR(DistanceConstraint) constraints;
} DrawConstraintsArgs;

// Draws 6 vertices per particle: a camera-facing square, cut to a circle by the fragment shader
typedef struct {
    Matrix            view_proj;
    GPU_PTR(Particle) particles;
    Vector3           camera_right;
    Vector3           camera_up;
    f32               radius;
} DrawParticlesArgs;

// One UI rectangle or text glyph, drawn as 6 vertices
typedef struct {
    Vector2 pos;           // top-left corner, pixels from the window's top-left
    Vector2 size;          // pixels
    Vector2 uv_min;        // font atlas pixels (text only)
    Vector2 uv_max;
    Vector4 color;         // RGBA, 0..1
    Vector4 corner_radius; // pixels: top-left, top-right, bottom-left, bottom-right
    u32     textured;      // 1: alpha comes from the font atlas
} UiQuad;

typedef struct {
    GPU_PTR(UiQuad) quads;
    GPU_PTR(u32)    atlas; // font atlas, 1 byte per pixel, 4 pixels per u32
    Vector2         screen_size;
    u32             atlas_width;
} DrawUiArgs;

#endif // SHARED_H