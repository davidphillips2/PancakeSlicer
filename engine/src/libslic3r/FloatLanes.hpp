#ifndef slic3r_FloatLanes_hpp_
#define slic3r_FloatLanes_hpp_

#include <Eigen/Core>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace Slic3r {

using FloatLanes = Eigen::Array4f;

struct LaneMask
{
#if defined(__SSE2__) || defined(_M_X64)
    __m128 v;

    LaneMask operator&(const LaneMask &o) const { return { _mm_and_ps(v, o.v) }; }
    LaneMask operator|(const LaneMask &o) const { return { _mm_or_ps(v, o.v) }; }
    LaneMask operator~() const { return { _mm_xor_ps(v, _mm_castsi128_ps(_mm_set1_epi32(-1))) }; }
    unsigned bits() const { return unsigned(_mm_movemask_ps(v)); }
#elif defined(__aarch64__) || defined(_M_ARM64)
    uint32x4_t v;

    LaneMask operator&(const LaneMask &o) const { return { vandq_u32(v, o.v) }; }
    LaneMask operator|(const LaneMask &o) const { return { vorrq_u32(v, o.v) }; }
    LaneMask operator~() const { return { vmvnq_u32(v) }; }
    unsigned bits() const
    {
        static constexpr uint32_t weights[4] = {1, 2, 4, 8};
        return vaddvq_u32(vandq_u32(v, vld1q_u32(weights)));
    }
#else
    unsigned v;

    LaneMask operator&(const LaneMask &o) const { return { v & o.v }; }
    LaneMask operator|(const LaneMask &o) const { return { v | o.v }; }
    LaneMask operator~() const { return { ~v & 15u }; }
    unsigned bits() const { return v; }
#endif
};

inline unsigned lane_bits(const LaneMask &low, const LaneMask &high)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    static constexpr uint16_t weights[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    return vaddvq_u16(vandq_u16(vuzp1q_u16(vreinterpretq_u16_u32(low.v), vreinterpretq_u16_u32(high.v)), vld1q_u16(weights)));
#else
    return low.bits() | high.bits() << 4;
#endif
}

inline int lowest_lane(unsigned mask)
{
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long lane;
    _BitScanForward(&lane, mask);
    return int(lane);
#else
    return __builtin_ctz(mask);
#endif
}

inline LaneMask lanes_below(const FloatLanes &l, const FloatLanes &r)
{
#if defined(__SSE2__) || defined(_M_X64)
    return { _mm_cmplt_ps(_mm_loadu_ps(l.data()), _mm_loadu_ps(r.data())) };
#elif defined(__aarch64__) || defined(_M_ARM64)
    return { vcltq_f32(vld1q_f32(l.data()), vld1q_f32(r.data())) };
#else
    return { unsigned(l[0] < r[0]) | unsigned(l[1] < r[1]) << 1 | unsigned(l[2] < r[2]) << 2 | unsigned(l[3] < r[3]) << 3 };
#endif
}

inline LaneMask lanes_at_most(const FloatLanes &l, const FloatLanes &r)
{
#if defined(__SSE2__) || defined(_M_X64)
    return { _mm_cmple_ps(_mm_loadu_ps(l.data()), _mm_loadu_ps(r.data())) };
#elif defined(__aarch64__) || defined(_M_ARM64)
    return { vcleq_f32(vld1q_f32(l.data()), vld1q_f32(r.data())) };
#else
    return { unsigned(l[0] <= r[0]) | unsigned(l[1] <= r[1]) << 1 | unsigned(l[2] <= r[2]) << 2 | unsigned(l[3] <= r[3]) << 3 };
#endif
}

inline float float_below(double value)
{
    const float out = float(value);
    if (!(double(out) > value))
        return out;
    uint32_t bits;
    std::memcpy(&bits, &out, sizeof(bits));
    bits = out == 0.f ? 0x80000001u : out > 0.f ? bits - 1 : bits + 1;
    float next;
    std::memcpy(&next, &bits, sizeof(next));
    return next;
}

inline float float_above(double value) { return -float_below(-value); }

}

#endif
