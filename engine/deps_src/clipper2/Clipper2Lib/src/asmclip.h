#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { ASMCLIP_OK = 0, ASMCLIP_FAILED = 1, ASMCLIP_CAPACITY = 2 };
enum { ASMCLIP_SUBJECT = 0, ASMCLIP_CLIP = 1, ASMCLIP_OPEN = 2 };

typedef struct {
    const int64_t *xy;
    size_t         count;
} AsmclipView;

typedef struct {
    const AsmclipView *subject;
    uint64_t           subject_count;
    double             delta;
    double             miter_limit;
    uint32_t           op;
    uint32_t           fill;
    uint32_t           reverse;
    uint32_t           preserve_collinear;
    uint32_t           tree;
    uint32_t           open;
} AsmclipRequest;

typedef struct {
    uint32_t path;
    uint32_t parent;
} AsmclipNode;

typedef struct {
    uint32_t at;
    uint32_t count;
    uint32_t type;
    uint32_t spare;
} AsmclipLoad;

typedef struct {
    const int64_t     *xy;
    const uint32_t    *counts;
    uint64_t           point_count;
    uint32_t           path_count;
    uint32_t           status;
    const AsmclipNode *nodes;
    uint32_t           node_count;
    uint32_t           busy;
    const AsmclipLoad *loads;
    uint32_t           load_count;
    uint32_t           open;
} AsmclipResult;

void *asmclip_create(void);
void  asmclip_destroy(void *ctx);
void  asmclip_trim(void *ctx);
void  asmclip_box(const int64_t *xy, size_t count, int64_t box[4]);
void  asmclip_begin(void *ctx);
int   asmclip_add(void *ctx, const AsmclipView *paths, uint64_t count, uint32_t type);
int   asmclip_run(void *ctx, const AsmclipRequest *req);
int   asmclip_offset(void *ctx, const AsmclipRequest *req);

#ifdef __cplusplus
}
#endif
