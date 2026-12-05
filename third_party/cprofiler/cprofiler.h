#ifndef CPROFILER_H
#define CPROFILER_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <stdalign.h>

#define CPROFILER_ARENA_HEADER 64
#define CPROFILER_ALIGN_POW2(x, a) (((x) + (a) - 1) & ~((uint64_t)(a) - 1))

typedef struct {
    uint64_t cap;
    uint64_t pos;
} CProfilerArena;

typedef struct {
    const char* label;
    uint64_t    timestamp;
} CProfilerEvent;

typedef struct {
    CProfilerArena* arena;
    CProfilerEvent* events;

    uint64_t event_cursor;
    uint64_t event_cnt;
    uint64_t event_cap;
    uint64_t arena_pop_to_pos;
} CProfilerContext;

typedef struct CProfilerNode CProfilerNode;
struct CProfilerNode {
    const char* label;
    uint64_t    time;

    CProfilerNode* parent;
    CProfilerNode* first_child;
    CProfilerNode* last_child;
    CProfilerNode* next_sibling;
};

#define CPROFILER_CONCAT_(a,b) a##b
#define CPROFILER_CONCAT(a,b) CPROFILER_CONCAT_(a,b)
#define CPROFILER_FRAME_START() cprofiler_push("_FRAME_")
#define CPROFILE(label) \
    cprofiler_push(label); \
    const char* CPROFILER_CONCAT(cprofiler_zone_, __LINE__) __attribute__((cleanup(cprofiler_end_))) = (label)

void cprofiler_create(uint64_t n_events);
void cprofiler_push(const char* label);
CProfilerNode* cprofiler_get_call_tree();
char* cprofiler_get_call_tree_str(CProfilerNode* tree_root);
void cprofiler_destroy();
static inline void cprofiler_end_(const char** unused) {
    (void)unused; cprofiler_push("_END_");
}

CProfilerArena* cprofiler_arena_alloc(uint64_t size);
void* cprofiler_arena_push(CProfilerArena* arena, uint64_t size);
void cprofiler_arena_pop_to(CProfilerArena* arena, uint64_t pos);

#ifdef CPROFILER_IMPLEMENTATION

// Profiler ---
    static CProfilerContext cprofiler_;

    void cprofiler_create(uint64_t n_events) {
        cprofiler_.arena  = cprofiler_arena_alloc(n_events * sizeof(CProfilerEvent) + 1024*1024);
        cprofiler_.events = cprofiler_arena_push(cprofiler_.arena, n_events * sizeof(CProfilerEvent));

        cprofiler_.event_cursor = 0;
        cprofiler_.event_cnt    = 0;
        cprofiler_.event_cap    = n_events;
        cprofiler_.arena_pop_to_pos = cprofiler_.arena->pos;
    }

    void cprofiler_push(const char* label) {
        if (cprofiler_.event_cnt >= cprofiler_.event_cap) {
            return;
        }
        struct timespec cprofiler_ts;
        clock_gettime(CLOCK_MONOTONIC, &cprofiler_ts);
        cprofiler_.events[cprofiler_.event_cnt].timestamp = cprofiler_ts.tv_sec * 1000000000ull + cprofiler_ts.tv_nsec;
        cprofiler_.events[cprofiler_.event_cnt].label = label;
        cprofiler_.event_cnt++;
    }

    CProfilerNode* cprofiler_get_call_tree() {
        CProfilerArena*  arena = cprofiler_.arena;
        cprofiler_arena_pop_to(arena, cprofiler_.arena_pop_to_pos);

        CProfilerNode*   current_node = cprofiler_arena_push(arena, sizeof(CProfilerNode));
        CProfilerNode*   root         = current_node;
        memset(current_node, 0, sizeof(CProfilerNode));
        current_node->label = "_ROOT_";
        
        int frame_ended    = 0;
        int max_iterations = 1000;
        int iterations     = 0;
        
        while (!frame_ended && (iterations < max_iterations)) {
            CProfilerEvent* event = &(cprofiler_.events[cprofiler_.event_cursor++]);
            if (strcmp(event->label, "_FRAME_") == 0) {
                frame_ended = 1;
            }
            else if (strcmp(event->label, "_END_") == 0) {
                current_node->time = (event->timestamp - current_node->time);
                current_node = current_node->parent;
            }
            else {
                CProfilerNode* child_node = cprofiler_arena_push(arena, sizeof(CProfilerNode));
                memset(child_node, 0, sizeof(CProfilerNode));
                child_node->parent = current_node;
                child_node->time   = event->timestamp;
                child_node->label  = event->label;

                if (current_node->first_child == NULL) {
                    current_node->first_child = child_node;
                    current_node->last_child  = child_node;
                }
                else {
                    current_node->last_child->next_sibling = child_node;
                    current_node->last_child = child_node;
                }
                current_node = child_node;
            }
            iterations++;
        }
        return root;
    }

    char* cprofiler_get_call_tree_str(CProfilerNode* tree_root) {
        if (!tree_root->first_child) {
            return NULL;
        }

        CProfilerNode* current_node = tree_root->first_child;
        uint32_t depth = 0;
        const uint32_t indent = 2;

        CProfilerArena* arena = cprofiler_.arena;
        char* result = (char*)arena + arena->pos;

        while (1) {
            int len   = 1 + snprintf(NULL, 0, "%*s%s : %f ms\n", depth*indent, "", current_node->label, current_node->time / 1000000.0);
            char* str = cprofiler_arena_push(arena, len);
            snprintf(str, len, "%*s%s : %f ms\n", depth*indent, "", current_node->label, current_node->time / 1000000.0);
            arena->pos--; // Get rid of null character

            if (current_node->first_child != NULL) {
                current_node = current_node->first_child;
                depth++;
            }
            else if (current_node->next_sibling != NULL) {
                current_node = current_node->next_sibling;
            }
            else if (current_node->parent != NULL && current_node->parent->next_sibling != NULL) {
                current_node = current_node->parent->next_sibling;
                depth--;
            }
            else {
                break;
            }
        }
        // Put a null character at the end
        char* null_character = cprofiler_arena_push(arena, 1);
        *null_character = '\0';
        return result;
    }

    void cprofiler_destroy() {
        free(cprofiler_.arena);
    }

// Arena ---
    CProfilerArena* cprofiler_arena_alloc(uint64_t size) {
        CProfilerArena* arena = malloc(size);
        if (!arena) {
            return NULL;
        }
        arena->cap = size;
        arena->pos = CPROFILER_ARENA_HEADER;
        return arena;
    }
    void* cprofiler_arena_push(CProfilerArena* arena, uint64_t size) {
        if (arena->pos + size > arena->cap) {
            return NULL;
        }
        uint64_t initial_pos = arena->pos;
        arena->pos += size;
        return (uint8_t*)arena + initial_pos;
    }
    void cprofiler_arena_pop_to(CProfilerArena* arena, uint64_t pos) {
        arena->pos = pos;
        if (arena->pos < CPROFILER_ARENA_HEADER) {
            arena->pos = CPROFILER_ARENA_HEADER;
        }
    }

#endif // CPROFILER_IMPLEMENTATION
#endif // CPROFILER_H
