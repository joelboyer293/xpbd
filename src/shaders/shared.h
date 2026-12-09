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

typedef struct {
    u32  p1;
    u32  p2;
    f32  rest_distance;
    f32  compliance;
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
} XPBDSolveArgs;

typedef struct {
    GPU_PTR(Particle) particles;
    f32               dt;
    u32               particle_count;
} XPBDUpdateArgs;

#endif // SHARED_H