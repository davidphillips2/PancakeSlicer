#include <jemalloc/jemalloc.h>
#include <oneapi/tbb/scalable_allocator.h>
#include <stdint.h>
#include <stdlib.h>

const char *malloc_conf = "thp:always,percpu_arena:phycpu";
static int low_memory;

void *scalable_malloc(size_t size) { return malloc(size); }
void scalable_free(void *block) { free(block); }
void *scalable_realloc(void *block, size_t size) { return realloc(block, size); }
void *scalable_calloc(size_t count, size_t size) { return calloc(count, size); }
int scalable_posix_memalign(void **block, size_t alignment, size_t size) { return posix_memalign(block, alignment, size); }
void *scalable_aligned_malloc(size_t size, size_t alignment)
{
    void *block = NULL;
    return posix_memalign(&block, alignment < sizeof(void *) ? sizeof(void *) : alignment, size) == 0 ? block : NULL;
}
void scalable_aligned_free(void *block) { free(block); }
size_t scalable_msize(void *block) { return malloc_usable_size(block); }
int scalable_allocation_mode(int mode, intptr_t value)
{
    if (mode == TBBMALLOC_SET_SOFT_HEAP_LIMIT)
        low_memory = value <= 1 << 20;
    return TBBMALLOC_OK;
}
int scalable_allocation_command(int command, void *param)
{
    return low_memory && mallctl("arena.4096.purge", NULL, NULL, NULL, 0) == 0 ? TBBMALLOC_OK : TBBMALLOC_NO_EFFECT;
}
