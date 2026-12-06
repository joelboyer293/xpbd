// Types shared by C and Slang. Included by app.c (after base.h and raylib.h)
// and by the shaders. One definition, so both sides always agree on the layout
// (slangc uses -fvk-use-scalar-layout, which matches C struct layout).
#pragma once

#ifdef __SLANG__
    #define GPU_PTR(T) T*   // a real pointer in the shader...
    typedef float3 Vector3;
    typedef uint   u32;
    typedef float  f32;
#else
    #define GPU_PTR(T) u64  // ...and its address (GpuPtr.gpu) in C
#endif

typedef struct {
    Vector3 prev_pos;
    Vector3 pos;
    Vector3 vel;
    f32     w; // inverse mass, 0 = fixed
} Particle;

// predict.slang
#define PREDICT_GROUP_SIZE 64
typedef struct {
    GPU_PTR(Particle) particles;
    Vector3           gravity;
    f32               dt;
    u32               count;
} PredictArgs;
