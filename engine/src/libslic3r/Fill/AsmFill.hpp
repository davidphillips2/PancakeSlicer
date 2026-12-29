#pragma once

#ifdef PANCAKE_X86_ASM
#include "../asm/Dispatch.hpp"
#include <cstdint>
#include <cstddef>

namespace Slic3r::AsmFill {

inline bool available()
{
    static const bool enabled = avx512_enabled("PANCAKE_DISABLE_FILL_ASM");
    return enabled;
}

extern "C" void asmfill_nearest(const double *x, const double *y, size_t *indices, size_t count, size_t excluded);
extern "C" void asmfill_hatch(int64_t first, int64_t stride, int64_t *numerators);
extern "C" void asmfill_wave(const double *phase, int64_t *out, size_t count, int64_t origin, double offset, double scale);
extern "C" size_t asmfill_intervals(const int64_t *low, const int64_t *high, size_t count, int64_t min, int64_t max, size_t *edges);
extern "C" unsigned asmfill_crossings(const int64_t *x, const int64_t *y, int64_t ax, int64_t ay, int64_t dx, int64_t dy);

}
#endif
