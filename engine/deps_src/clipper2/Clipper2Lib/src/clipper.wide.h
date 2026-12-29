#ifndef CLIPPER_WIDE_H
#define CLIPPER_WIDE_H

#if defined(PANCAKE_X86_ASM) && !defined(USINGZ)
#define CLIPPER2_LANES
#include <cstdlib>
#include <immintrin.h>

#define LANE_TARGET __attribute__((target("avx512f,avx512dq,avx512vl,bmi,bmi2,lzcnt,popcnt")))

static const bool use_lanes = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") &&
  __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("bmi2") && !std::getenv("PANCAKE_DISABLE_CLIPPER_ASM");

LANE_TARGET static inline void Unzip(const void* points, __m512i& x, __m512i& y)
{
  const __m512i low = _mm512_loadu_si512(points), high = _mm512_loadu_si512(static_cast<const char*>(points) + 64);
  x = _mm512_permutex2var_epi64(low, _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14), high);
  y = _mm512_permutex2var_epi64(low, _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15), high);
}
#endif

#endif
