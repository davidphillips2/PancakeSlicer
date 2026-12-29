#ifndef slic3r_Geometry_VoronoiTraits_hpp_
#define slic3r_Geometry_VoronoiTraits_hpp_

#include <boost/polygon/voronoi.hpp>

#include "VoronoiCircles.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <type_traits>
#include <utility>

namespace Slic3r::Geometry {

class VoronoiInt
{
public:
    VoronoiInt() {}
    VoronoiInt(int32_t value) { assign(value); }
    VoronoiInt(int64_t value) { assign(value); }
    VoronoiInt(const VoronoiInt &other) : m_count(other.m_count) { copy_limbs(other); }

    VoronoiInt& operator=(int32_t value) { assign(value); return *this; }
    VoronoiInt& operator=(int64_t value) { assign(value); return *this; }
    VoronoiInt& operator=(const VoronoiInt &other)
    {
        m_count = other.m_count;
        copy_limbs(other);
        return *this;
    }

    int32_t count() const { return m_count; }
    int     size() const { return m_count < 0 ? -m_count : m_count; }
    uint32_t chunk(int i) const { return uint32_t(m_limbs[i >> 1] >> ((i & 1) << 5)); }

    VoronoiInt operator-() const
    {
        VoronoiInt out = *this;
        out.m_count    = -out.m_count;
        return out;
    }

    VoronoiInt operator+(const VoronoiInt &other) const
    {
        VoronoiInt out;
        if (single() && other.single())
            out.combine_single(*this, other, other.m_count);
        else
            out.combine(*this, other, false);
        return out;
    }

    VoronoiInt operator-(const VoronoiInt &other) const
    {
        VoronoiInt out;
        if (single() && other.single())
            out.combine_single(*this, other, -other.m_count);
        else
            out.combine(*this, other, true);
        return out;
    }

    VoronoiInt operator*(const VoronoiInt &other) const
    {
        VoronoiInt out;
        if (single() && other.single()) {
            const int size = this->size() + other.size();
            out.m_limbs[0] = Circles::multiply_limbs(m_limbs[0], other.m_limbs[0], out.m_limbs[1]);
            out.set_count(size, (m_count ^ other.m_count) < 0);
        } else
            out.multiply(*this, other);
        return out;
    }

    VoronoiInt operator*(int32_t value) const { return *this * VoronoiInt(value); }
    VoronoiInt operator*(int64_t value) const { return *this * VoronoiInt(value); }

    std::pair<double, int> p() const
    {
        std::pair<double, int> out(0., 0);
        const int              size = this->size();
        if (size == 0)
            return out;
        if (size <= 2)
            out.first = double(m_limbs[0]);
        else {
            const uint64_t top = (size & 1) ? (m_limbs[size >> 1] << 32) | (m_limbs[(size >> 1) - 1] >> 32) : m_limbs[(size >> 1) - 1];
            out.first          = double(top) * 4294967296. + double(chunk(size - 3));
            out.second         = (size - 3) * 32;
        }
        if (m_count < 0)
            out.first = -out.first;
        return out;
    }

    double d() const
    {
        const std::pair<double, int> value = p();
        return std::ldexp(value.first, value.second);
    }

private:
    static constexpr int max_chunks   = 64;
    static constexpr int inline_limbs = 4;

    void copy_limbs(const VoronoiInt &other)
    {
        std::memcpy(m_limbs, other.m_limbs, inline_limbs * sizeof(uint64_t));
        if (const int limbs = other.limbs(); limbs > inline_limbs)
            std::copy_n(other.m_limbs + inline_limbs, limbs - inline_limbs, m_limbs + inline_limbs);
    }

    int  limbs() const { return (size() + 1) >> 1; }
    bool single() const { return unsigned(m_count + 2) <= 4 && m_count != 0; }

    void set_count(int size, bool negative)
    {
        const int trimmed = size - (chunk(size - 1) == 0);
        m_count           = negative ? -trimmed : trimmed;
    }

    void combine_single(const VoronoiInt &l, const VoronoiInt &r, int32_t r_count)
    {
        const uint64_t a = l.m_limbs[0], b = r.m_limbs[0];
        const int      l_size = l.size(), r_size = r.size();
        if ((l.m_count ^ r_count) >= 0) {
            const uint64_t total = a + b;
            const int      size  = std::max(l_size, r_size);
            m_limbs[0]           = total;
            m_limbs[1]           = 1;
            const int grown      = size + (size == 1 ? (total >> 32) != 0 : total < a);
            m_count              = l.m_count < 0 ? -grown : grown;
        } else {
            const bool swap = l_size == r_size ? a < b : l_size < r_size;
            const int  size = l_size != r_size ? 2 : ((a ^ b) >> 32) != 0 ? 2 : 1;
            if (l_size == r_size && a == b) {
                m_count = 0;
                return;
            }
            m_limbs[0] = swap ? b - a : a - b;
            set_count(size, (l.m_count < 0) != swap);
        }
    }

    void assign(int64_t value)
    {
        const uint64_t magnitude = value < 0 ? -uint64_t(value) : uint64_t(value);
        m_limbs[0]               = magnitude;
        m_count                  = magnitude == 0 ? 0 : (magnitude >> 32) != 0 ? 2 : 1;
        if (value < 0)
            m_count = -m_count;
    }

    void combine(const VoronoiInt &l, const VoronoiInt &r, bool subtract)
    {
        if (l.m_count == 0) {
            *this = r;
            if (subtract)
                m_count = -m_count;
            return;
        }
        if (r.m_count == 0) {
            *this = l;
            return;
        }
        if (((l.m_count > 0) != (r.m_count > 0)) != subtract)
            difference(l, r);
        else
            sum(l, r);
        if (l.m_count < 0)
            m_count = -m_count;
    }

    void sum(const VoronoiInt &l, const VoronoiInt &r)
    {
        const bool        swap = l.size() < r.size();
        const VoronoiInt &a = swap ? r : l, &b = swap ? l : r;
        const int         size = a.size(), a_limbs = a.limbs(), b_limbs = b.limbs();
        unsigned char     carry = 0;
        int               i     = 0;
        for (; i < b_limbs; ++i)
            carry = Circles::add_limbs(carry, a.m_limbs[i], b.m_limbs[i], m_limbs[i]);
        for (; i < a_limbs; ++i)
            carry = Circles::add_limbs(carry, a.m_limbs[i], 0, m_limbs[i]);
        m_count = size;
        if (size == max_chunks)
            return;
        if (size & 1)
            m_count += (m_limbs[a_limbs - 1] >> 32) != 0;
        else if (carry != 0) {
            m_limbs[a_limbs] = carry;
            ++m_count;
        }
    }

    void difference(const VoronoiInt &l, const VoronoiInt &r)
    {
        int  size    = l.size();
        int  smaller = r.size();
        bool swap    = size < smaller;
        if (swap)
            std::swap(size, smaller);
        else if (size == smaller) {
            int top = l.limbs() - 1;
            while (top >= 0 && l.m_limbs[top] == r.m_limbs[top])
                --top;
            if (top < 0) {
                m_count = 0;
                return;
            }
            swap    = l.m_limbs[top] < r.m_limbs[top];
            size    = top * 2 + (((l.m_limbs[top] ^ r.m_limbs[top]) >> 32) != 0 ? 2 : 1);
            smaller = size;
        }
        const uint64_t *a = swap ? r.m_limbs : l.m_limbs, *b = swap ? l.m_limbs : r.m_limbs;
        const int       a_limbs = (size + 1) >> 1, b_limbs = (smaller + 1) >> 1;
        unsigned char   borrow = 0;
        int             i      = 0;
        for (; i < b_limbs; ++i)
            borrow = Circles::subtract_limbs(borrow, a[i], b[i], m_limbs[i]);
        for (; i < a_limbs; ++i)
            borrow = Circles::subtract_limbs(borrow, a[i], 0, m_limbs[i]);
        if (size & 1)
            m_limbs[a_limbs - 1] &= 0xffffffffull;
        set_count(size, swap);
    }

    void multiply(const VoronoiInt &l, const VoronoiInt &r)
    {
        if (l.m_count == 0 || r.m_count == 0) {
            m_count = 0;
            return;
        }
        const int l_limbs = l.limbs(), r_limbs = r.limbs();
        const int size = l.size() + r.size();
        if (size > max_chunks) {
            multiply_truncated(l, r);
            return;
        }
        const int out_limbs = (size + 1) >> 1;
        switch (r_limbs) {
        case 1: multiply_fixed<1>(l, r, l_limbs, 1, out_limbs); break;
        case 2: multiply_fixed<2>(l, r, l_limbs, 2, out_limbs); break;
        case 3: multiply_fixed<3>(l, r, l_limbs, 3, out_limbs); break;
        case 4: multiply_fixed<4>(l, r, l_limbs, 4, out_limbs); break;
        default: multiply_fixed<0>(l, r, l_limbs, r_limbs, out_limbs); break;
        }
        set_count(size, (l.m_count > 0) != (r.m_count > 0));
    }

    template<int Fixed> void multiply_fixed(const VoronoiInt &l, const VoronoiInt &r, int l_limbs, int r_count, int out_limbs)
    {
        const int r_limbs = Fixed == 0 ? r_count : Fixed;
        uint64_t  carry   = 0;
        for (int j = 0; j < r_limbs; ++j)
            m_limbs[j] = Circles::multiply_add_limbs(l.m_limbs[0], r.m_limbs[j], carry, 0, carry);
        if (r_limbs < out_limbs)
            m_limbs[r_limbs] = carry;
        for (int i = 1; i < l_limbs; ++i) {
            carry = 0;
            for (int j = 0; j < r_limbs; ++j)
                m_limbs[i + j] = Circles::multiply_add_limbs(l.m_limbs[i], r.m_limbs[j], m_limbs[i + j], carry, carry);
            if (i + r_limbs < out_limbs)
                m_limbs[i + r_limbs] = carry;
        }
    }

    void multiply_truncated(const VoronoiInt &l, const VoronoiInt &r)
    {
        const int l_limbs = l.limbs(), r_limbs = r.limbs(), out_limbs = max_chunks / 2;
        std::fill_n(m_limbs, out_limbs, 0);
        for (int i = 0; i < l_limbs; ++i) {
            uint64_t carry = 0;
            for (int j = 0; j < r_limbs && i + j < out_limbs; ++j)
                m_limbs[i + j] = Circles::multiply_add_limbs(l.m_limbs[i], r.m_limbs[j], m_limbs[i + j], carry, carry);
            if (i + r_limbs < out_limbs)
                m_limbs[i + r_limbs] = carry;
        }
        m_count = (l.m_count > 0) != (r.m_count > 0) ? -max_chunks : max_chunks;
    }

    uint64_t m_limbs[max_chunks / 2];
    int32_t  m_count;
};

inline bool is_pos(const VoronoiInt &value) { return value.count() > 0; }
inline bool is_neg(const VoronoiInt &value) { return value.count() < 0; }
inline bool is_zero(const VoronoiInt &value) { return value.count() == 0; }

class VoronoiFloat
{
public:
    explicit VoronoiFloat(double value) { split(value, 0); }
    VoronoiFloat(double value, int exponent) { split(value, exponent); }

    bool is_pos() const { return m_value > 0; }
    bool is_neg() const { return m_value < 0; }
    bool is_zero() const { return m_value == 0; }

    VoronoiFloat operator-() const { return VoronoiFloat(-m_value, m_exponent); }
    VoronoiFloat operator+(const VoronoiFloat &other) const { return sum(other, other.m_value); }
    VoronoiFloat operator-(const VoronoiFloat &other) const { return sum(other, -other.m_value); }
    VoronoiFloat operator*(const VoronoiFloat &other) const { return VoronoiFloat(m_value * other.m_value, m_exponent + other.m_exponent); }
    VoronoiFloat operator/(const VoronoiFloat &other) const { return VoronoiFloat(m_value / other.m_value, m_exponent - other.m_exponent); }
    VoronoiFloat& operator+=(const VoronoiFloat &other) { return *this = *this + other; }
    VoronoiFloat& operator-=(const VoronoiFloat &other) { return *this = *this - other; }
    VoronoiFloat& operator*=(const VoronoiFloat &other) { return *this = *this * other; }
    VoronoiFloat& operator/=(const VoronoiFloat &other) { return *this = *this / other; }

    VoronoiFloat sqrt() const
    {
        const int odd = m_exponent & 1;
        return VoronoiFloat(std::sqrt(odd ? m_value * 2. : m_value), (m_exponent - odd) >> 1);
    }

    double d() const { return m_exponent >= -1000 && m_exponent <= 1000 ? m_value * power(m_exponent) : std::ldexp(m_value, m_exponent); }

private:
    static constexpr int max_significant_exponent_difference = 54;

    static double power(int exponent)
    {
        const uint64_t bits = uint64_t(1023 + exponent) << 52;
        double         out;
        std::memcpy(&out, &bits, sizeof(out));
        return out;
    }

    void split(double value, int exponent)
    {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        const int biased = int(bits >> 52) & 0x7ff;
        if (biased == 0 || biased == 0x7ff) {
            m_value = std::frexp(value, &m_exponent);
            m_exponent += exponent;
            return;
        }
        bits = (bits & ~(uint64_t(0x7ff) << 52)) | (uint64_t(1022) << 52);
        std::memcpy(&m_value, &bits, sizeof(bits));
        m_exponent = biased - 1022 + exponent;
    }

    VoronoiFloat sum(const VoronoiFloat &other, double other_value) const
    {
        if (m_value == 0. || other.m_exponent > m_exponent + max_significant_exponent_difference)
            return VoronoiFloat(other_value, other.m_exponent);
        if (other_value == 0. || m_exponent > other.m_exponent + max_significant_exponent_difference)
            return *this;
        return m_exponent >= other.m_exponent ?
            VoronoiFloat(m_value * power(m_exponent - other.m_exponent) + other_value, other.m_exponent) :
            VoronoiFloat(other_value * power(other.m_exponent - m_exponent) + m_value, m_exponent);
    }

    double m_value;
    int    m_exponent;
};

inline bool         is_pos(const VoronoiFloat &value) { return value.is_pos(); }
inline bool         is_neg(const VoronoiFloat &value) { return value.is_neg(); }
inline bool         is_zero(const VoronoiFloat &value) { return value.is_zero(); }
inline VoronoiFloat get_sqrt(const VoronoiFloat &value) { return value.sqrt(); }

struct VoronoiNumbers
{
    struct ToFloat
    {
        template<typename T> double operator()(const T &value) const { return double(value); }
        double operator()(const VoronoiInt &value) const { return value.d(); }
        double operator()(const VoronoiFloat &value) const { return value.d(); }
    };
    struct ToExtendedFloat
    {
        VoronoiFloat operator()(const VoronoiInt &value) const
        {
            const std::pair<double, int> p = value.p();
            return VoronoiFloat(p.first, p.second);
        }
    };

    using int_type               = boost::int32_t;
    using int_x2_type            = boost::int64_t;
    using uint_x2_type           = boost::uint64_t;
    using big_int_type           = VoronoiInt;
    using fpt_type               = double;
    using efpt_type              = VoronoiFloat;
    using ulp_cmp_type           = boost::polygon::detail::ulp_comparison<double>;
    using to_fpt_converter_type  = ToFloat;
    using to_efpt_converter_type = ToExtendedFloat;
};

struct VoronoiTraits : VoronoiNumbers {};

using VoronoiSite = boost::polygon::detail::site_event<boost::int32_t>;

struct VoronoiCircle : boost::polygon::detail::circle_event<double>
{
    enum Shape : uint8_t { ThreePoints, TwoPointsAndSegment, PointAndTwoSegments, ThreeSegments };
    enum Part : uint8_t { CentreX = 1, CentreY = 2, LowerX = 4 };

    VoronoiCircle() = default;
    VoronoiCircle(double x, double y, double lower_x) : boost::polygon::detail::circle_event<double>(x, y, lower_x) {}

    uint8_t pending = 0;
};

template<typename Site, typename Circle> struct VoronoiCircleMaker
{
    using Exact = typename boost::polygon::detail::voronoi_predicates<VoronoiNumbers>::template mp_circle_formation_functor<Site, Circle>;

    static bool meets_corner(const Site &site1, const Site &site2, const Site &site3)
    {
        const auto cross = [](int64_t ax, int64_t ay, int64_t bx, int64_t by) { return ax * by - ay * bx; };
        const auto on    = [&site1, &cross](const Site &line) {
            return cross(int64_t(line.x1()) - line.x0(), int64_t(line.y1()) - line.y0(), int64_t(site1.x()) - line.x0(), int64_t(site1.y()) - line.y0()) == 0;
        };
        return on(site2) && on(site3) &&
               cross(int64_t(site2.x1()) - site2.x0(), int64_t(site2.y1()) - site2.y0(), int64_t(site3.x1()) - site3.x0(), int64_t(site3.y1()) - site3.y0()) != 0;
    }

    static void form(VoronoiCircle::Shape shape, const Site &site1, const Site &site2, const Site &site3, int index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        if constexpr (std::is_same_v<Circle, VoronoiCircle>) {
            if (shape == VoronoiCircle::PointAndTwoSegments && meets_corner(site1, site2, site3))
                compute(shape, site1, site2, site3, index, circle, true, true, true);
            else
                circle.pending = uint8_t((recompute_x || (recompute_lower_x && shape == VoronoiCircle::ThreePoints) ? VoronoiCircle::CentreX : 0) | (recompute_y ? VoronoiCircle::CentreY : 0) | (recompute_lower_x ? VoronoiCircle::LowerX : 0));
        } else
            compute(shape, site1, site2, site3, index, circle, recompute_x, recompute_y, recompute_lower_x);
    }

    static void compute(VoronoiCircle::Shape shape, const Site &site1, const Site &site2, const Site &site3, int index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        switch (shape) {
        case VoronoiCircle::ThreePoints:
            Exact().ppp(site1, site2, site3, circle, recompute_x, recompute_y, recompute_lower_x);
            break;
        case VoronoiCircle::TwoPointsAndSegment:
            if (!Circles::two_points_and_segment(site1, site2, site3, index, circle, recompute_x, recompute_y, recompute_lower_x))
                Exact().pps(site1, site2, site3, index, circle, recompute_x, recompute_y, recompute_lower_x);
            break;
        case VoronoiCircle::PointAndTwoSegments:
            if (!Circles::point_and_two_segments(site1, site2, site3, index, circle, recompute_x, recompute_y, recompute_lower_x))
                Exact().pss(site1, site2, site3, index, circle, recompute_x, recompute_y, recompute_lower_x);
            break;
        case VoronoiCircle::ThreeSegments:
            if (!Circles::three_segments(site1, site2, site3, circle, recompute_x, recompute_y, recompute_lower_x))
                Exact().sss(site1, site2, site3, circle, recompute_x, recompute_y, recompute_lower_x);
            break;
        }
    }
};

}

namespace boost::polygon::detail {

template<>
template<typename Site, typename Circle>
class voronoi_predicates<Slic3r::Geometry::VoronoiTraits>::mp_circle_formation_functor
    : public voronoi_predicates<Slic3r::Geometry::VoronoiNumbers>::mp_circle_formation_functor<Site, Circle>
{
    using Shape = Slic3r::Geometry::VoronoiCircle;
    using Maker = Slic3r::Geometry::VoronoiCircleMaker<Site, Circle>;

public:
    void ppp(const Site &site1, const Site &site2, const Site &site3, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        Maker::form(Shape::ThreePoints, site1, site2, site3, 0, circle, recompute_x, recompute_y, recompute_lower_x);
    }

    void pps(const Site &site1, const Site &site2, const Site &site3, int segment_index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        Maker::form(Shape::TwoPointsAndSegment, site1, site2, site3, segment_index, circle, recompute_x, recompute_y, recompute_lower_x);
    }

    void pss(const Site &site1, const Site &site2, const Site &site3, int point_index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        Maker::form(Shape::PointAndTwoSegments, site1, site2, site3, point_index, circle, recompute_x, recompute_y, recompute_lower_x);
    }

    void sss(const Site &site1, const Site &site2, const Site &site3, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
    {
        Maker::form(Shape::ThreeSegments, site1, site2, site3, 0, circle, recompute_x, recompute_y, recompute_lower_x);
    }
};

}

#endif
