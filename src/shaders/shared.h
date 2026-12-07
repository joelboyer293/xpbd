#ifndef SHARED_H
#define SHARED_H

#ifdef __SLANG__
    #define GPU_PTR(T) T*  
    typedef float3 Vector3;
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

#define DEFAULT_GROUP_SIZE 64

typedef struct {
    GPU_PTR(Particle) particles;
    Vector3           gravity;
    f32               dt;
    u32               count;
} XPBDPredictArgs;

typedef struct {
    GPU_PTR(Particle) particles;
    f32               dt;
    u32               count;
} XPBDUpdateArgs;

#endif // SHARED_H