#define ARR_LEN(arr) ( sizeof(arr) / sizeof(arr[0]) )
#define FLIPPED(boolean) ( (boolean) ? 0 : 1 )
#define CLAMP(x, low, high) ( (x) < (low) ? (low) : (x) > (high) ? (high) : (x) )

typedef uint32_t b32;
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t  s32;
typedef int64_t  s64;
typedef float    f32;
typedef double   f64;

