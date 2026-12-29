#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { int32_t ax, ay, bx, by; } av_segment;

typedef struct {
    uint32_t cell;
    uint32_t vertex;
    uint32_t next, prev;
} av_edge;

typedef struct {
    uint32_t        cells, vertices, edges;
    uint32_t        strict;
    const uint32_t *cell_source;
    const uint32_t *cell_edge;
    const double (*vertex)[2];
    const uint32_t *vertex_edge;
    const av_edge  *edge;
    void           *context;
} av_diagram;

size_t av_arena_bytes(size_t count);

int    av_build(const av_segment *segments, uint32_t count, void *arena, av_diagram *out);

void   av_export_boost(const av_diagram *diagram, void *cells, void *vertices, void *edges);

#ifdef __cplusplus
}
#endif
