#ifndef slic3r_Geometry_VoronoiCircles_hpp_
#define slic3r_Geometry_VoronoiCircles_hpp_

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#define VORONOI_CARRY_X64
#endif

#ifdef _MSC_VER
#include <intrin.h>
#elif defined(VORONOI_CARRY_X64)
#include <immintrin.h>
#endif

namespace Slic3r::Geometry::Circles {

inline uint64_t multiply_limbs(uint64_t a, uint64_t b, uint64_t &high)
{
#ifdef __SIZEOF_INT128__
    const unsigned __int128 product = (unsigned __int128) a * b;
    high                            = uint64_t(product >> 64);
    return uint64_t(product);
#elif defined(_M_X64)
    return _umul128(a, b, &high);
#else
    const uint64_t a0 = uint32_t(a), a1 = a >> 32, b0 = uint32_t(b), b1 = b >> 32;
    const uint64_t low = a0 * b0, cross = a1 * b0 + (low >> 32), middle = a0 * b1 + uint32_t(cross);
    high               = a1 * b1 + (cross >> 32) + (middle >> 32);
    return a * b;
#endif
}

inline unsigned char add_limbs(unsigned char carry, uint64_t a, uint64_t b, uint64_t &out)
{
#ifdef VORONOI_CARRY_X64
    unsigned long long total;
    carry = _addcarry_u64(carry, a, b, &total);
    out   = total;
    return carry;
#else
    const uint64_t partial = a + b, total = partial + carry;
    out                    = total;
    return (partial < a) | (total < partial);
#endif
}

inline unsigned char subtract_limbs(unsigned char borrow, uint64_t a, uint64_t b, uint64_t &out)
{
#ifdef VORONOI_CARRY_X64
    unsigned long long total;
    borrow = _subborrow_u64(borrow, a, b, &total);
    out    = total;
    return borrow;
#else
    const uint64_t partial = a - b, total = partial - borrow;
    out                    = total;
    return (a < b) | (partial < borrow);
#endif
}

inline uint64_t multiply_add_limbs(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t &high)
{
#ifdef __SIZEOF_INT128__
    const unsigned __int128 total = (unsigned __int128) a * b + c + d;
    high                          = uint64_t(total >> 64);
    return uint64_t(total);
#else
    uint64_t top, low = multiply_limbs(a, b, top);
    low += c;
    top += low < c;
    low += d;
    high = top + (low < d);
    return low;
#endif
}

template<int N> struct Wide
{
    uint64_t limbs[N];

    Wide() {}
    Wide(int64_t value)
    {
        limbs[0] = uint64_t(value);
        for (int i = 1; i < N; ++i)
            limbs[i] = uint64_t(value >> 63);
    }
    template<int M> explicit Wide(const Wide<M> &other)
    {
        for (int i = 0; i < N; ++i)
            limbs[i] = other.limb(i);
    }

    uint64_t sign() const { return uint64_t(int64_t(limbs[N - 1]) >> 63); }
    uint64_t limb(int i) const { return i < N ? limbs[i] : sign(); }
    bool     negative() const { return int64_t(limbs[N - 1]) < 0; }
    bool     zero() const
    {
        uint64_t any = 0;
        for (int i = 0; i < N; ++i)
            any |= limbs[i];
        return any == 0;
    }

    double value() const
    {
        if constexpr (N == 1)
            return double(int64_t(limbs[0]));
        else {
            uint64_t       magnitude[N];
            const uint64_t mask  = sign();
            unsigned char  carry = (unsigned char) (mask & 1);
            for (int i = 0; i < N; ++i)
                carry = add_limbs(carry, limbs[i] ^ mask, 0, magnitude[i]);
            int top = N - 1;
            while (top > 0 && magnitude[top] == 0)
                --top;
            double out;
            if (top == 0)
                out = double(magnitude[0]);
            else {
                const bool     half  = (magnitude[top] >> 32) == 0;
                const uint64_t below = magnitude[top - 1];
                const uint64_t lead  = half ? magnitude[top] << 32 | below >> 32 : magnitude[top];
                const uint32_t rest  = half ? uint32_t(below) : uint32_t(below >> 32);
                const uint64_t scale = uint64_t(1023 + 64 * top - (half ? 64 : 32)) << 52;
                double         power;
                std::memcpy(&power, &scale, sizeof(power));
                out = (double(lead) * 4294967296. + double(rest)) * power;
            }
            return mask ? -out : out;
        }
    }
};

template<int R, int N, int M> Wide<R> add(const Wide<N> &a, const Wide<M> &b)
{
    Wide<R>       out;
    unsigned char carry = 0;
    for (int i = 0; i < R; ++i)
        carry = add_limbs(carry, a.limb(i), b.limb(i), out.limbs[i]);
    return out;
}

template<int R, int N, int M> Wide<R> subtract(const Wide<N> &a, const Wide<M> &b)
{
    Wide<R>       out;
    unsigned char borrow = 0;
    for (int i = 0; i < R; ++i)
        borrow = subtract_limbs(borrow, a.limb(i), b.limb(i), out.limbs[i]);
    return out;
}

template<int N, int M> Wide<N + M> multiply(const Wide<N> &a, const Wide<M> &b)
{
    if constexpr (N < M)
        return multiply(b, a);
    else {
        Wide<N + M> out;
        for (int j = 0; j < M; ++j) {
            uint64_t carry = 0;
            for (int i = 0; i < N; ++i)
                out.limbs[i + j] = multiply_add_limbs(a.limbs[i], b.limbs[j], carry, j > 0 ? out.limbs[i + j] : 0, carry);
            out.limbs[N + j] = carry;
        }
        const uint64_t a_sign = a.sign(), b_sign = b.sign();
        unsigned char  borrow = 0;
        for (int j = 0; j < M; ++j)
            borrow = subtract_limbs(borrow, out.limbs[N + j], b.limbs[j] & a_sign, out.limbs[N + j]);
        borrow = 0;
        for (int i = 0; i < N; ++i)
            borrow = subtract_limbs(borrow, out.limbs[M + i], a.limbs[i] & b_sign, out.limbs[M + i]);
        return out;
    }
}

template<int N> Wide<N + 1> scale(const Wide<N> &a, uint64_t by)
{
    Wide<N + 1> out;
    uint64_t    carry = 0;
    for (int i = 0; i < N; ++i)
        out.limbs[i] = multiply_add_limbs(a.limbs[i], by, carry, 0, carry);
    out.limbs[N] = carry - (by & a.sign());
    return out;
}

template<int N> Wide<2 * N> square(const Wide<N> &a)
{
    uint64_t       size[N];
    const uint64_t mask = a.sign();
    for (int i = 0, carry = int(mask & 1); i < N; ++i)
        carry = add_limbs((unsigned char) carry, a.limbs[i] ^ mask, 0, size[i]);

    Wide<2 * N> out(0);
    for (int i = 0; i + 1 < N; ++i) {
        uint64_t carry = 0;
        for (int j = i + 1; j < N; ++j)
            out.limbs[i + j] = multiply_add_limbs(size[i], size[j], carry, out.limbs[i + j], carry);
        out.limbs[i + N] = carry;
    }
    unsigned char carry = 0;
    uint64_t      shifted = 0;
    for (int i = 0; i < N; ++i) {
        uint64_t       high, low = multiply_limbs(size[i], size[i], high);
        const uint64_t first = out.limbs[2 * i], second = out.limbs[2 * i + 1];
        carry   = add_limbs(carry, first << 1 | shifted, low, out.limbs[2 * i]);
        carry   = add_limbs(carry, second << 1 | first >> 63, high, out.limbs[2 * i + 1]);
        shifted = second >> 63;
    }
    return out;
}

template<int N> Wide<N>     negate(const Wide<N> &a) { return subtract<N>(Wide<1>(0), a); }
template<int N> Wide<N>     twice(const Wide<N> &a) { return add<N>(a, a); }

inline double times(double a, double b)
{
    double out = a * b;
#if defined(__aarch64__) && defined(__GNUC__)
    __asm__("" : "+w"(out));
#endif
    return out;
}

inline bool same_side(double a, double b) { return (!(a < 0) && !(b < 0)) || (!(a > 0) && !(b > 0)); }

using One = Wide<1>;
using Two = Wide<2>;

struct Root
{
    uint64_t square;
    double   value;
    explicit Root(int64_t square) : square(uint64_t(square)), value(std::sqrt(double(square))) {}
};

struct RootPair
{
    Root   first, second;
    Two    product;
    double product_root;
    RootPair(int64_t a, int64_t b) : first(a), second(b), product(scale(One(a), second.square)), product_root(std::sqrt(product.value())) {}

    template<int S, int D> double whole_and_product(const Wide<S> &whole, const Wide<D> &factor) const
    {
        static_assert(2 * D + 2 <= 2 * S);
        const double a = whole.value(), b = times(factor.value(), product_root);
        return same_side(a, b) ? a + b : subtract<2 * S>(square(whole), multiply(square(factor), product)).value() / (a - b);
    }
};

template<int S, int N> class Pair
{
public:
    Pair(const Wide<N> &a, const Wide<N> &b, const RootPair &roots) : m_a(a), m_b(b), m_roots(roots) {}

    double sum()
    {
        const double a = times(m_a.value(), m_roots.first.value), b = times(m_b.value(), m_roots.second.value);
        if (same_side(a, b))
            return a + b;
        this->find_squares();
        return subtract<S>(m_first, m_second).value() / (a - b);
    }

    Wide<S> squares()
    {
        this->find_squares();
        return add<S>(m_first, m_second);
    }

    template<int D> Wide<D> doubled_product() const { return twice(Wide<D>(multiply(m_a, m_b))); }

private:
    void find_squares()
    {
        if (m_found)
            return;
        m_first  = Wide<S>(scale(square(m_a), m_roots.first.square));
        m_second = Wide<S>(scale(square(m_b), m_roots.second.square));
        m_found  = true;
    }

    const Wide<N>  &m_a, &m_b;
    const RootPair &m_roots;
    Wide<S>         m_first, m_second;
    bool            m_found{ false };
};

template<int S, int D, int N> double triple_sum(const Wide<N> *A, const RootPair &roots, const Root &last)
{
    Pair<S, N>   pair(A[0], A[1], roots);
    const double a = pair.sum(), b = times(A[2].value(), last.value);
    if (same_side(a, b))
        return a + b;
    return roots.whole_and_product(subtract<S>(pair.squares(), scale(square(A[2]), last.square)), pair.template doubled_product<D>()) / (a - b);
}

inline double triple_sum_and_whole(const Two *A, const Two &rest, const RootPair &roots, const Root &last)
{
    Pair<4, 2>   pair(A[0], A[1], roots);
    const double a = pair.sum(), c = times(A[2].value(), last.value), d = rest.value();
    const auto   last_square = Wide<4>(scale(square(A[2]), last.square)), rest_square = square(rest);
    const double b = same_side(c, d) ? c + d : subtract<4>(last_square, rest_square).value() / (c - d);
    if (same_side(a, b))
        return a + b;
    const Wide<4> whole = subtract<4>(subtract<4>(pair.squares(), last_square), rest_square);
    const Wide<3> doubled = pair.doubled_product<3>();
    const Wide<4> mixed = negate(twice(multiply(A[2], rest)));
    const double  e = roots.whole_and_product(whole, doubled), f = times(mixed.value(), last.value);
    if (same_side(e, f))
        return (e + f) / (a - b);
    const Wide<8> remainder = subtract<8>(add<8>(square(whole), multiply(square(doubled), roots.product)), Wide<8>(scale(square(mixed), last.square)));
    return roots.whole_and_product(remainder, twice(multiply(whole, doubled))) / (e - f) / (a - b);
}

inline bool fits(std::int32_t value) { return uint32_t(value) + (uint32_t(1) << 29) < uint32_t(1) << 30; }
template<typename Point> bool fits(const Point &point) { return fits(point.x()) && fits(point.y()); }
template<typename Site> bool  site_fits(const Site &site) { return fits(site.point0()) && fits(site.point1()); }

template<typename Site, typename Circle>
bool three_segments(const Site &site1, const Site &site2, const Site &site3, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
{
    if (!site_fits(site1) || !site_fits(site2) || !site_fits(site3))
        return false;
    const Site *sites[3] = { &site1, &site2, &site3 };
    int64_t     a[3], b[3], c[3];
    for (int i = 0; i < 3; ++i) {
        const Site &site = *sites[i];
        a[i]             = int64_t(site.x1()) - int64_t(site.x0());
        b[i]             = int64_t(site.y1()) - int64_t(site.y0());
        c[i]             = int64_t(site.x0()) * int64_t(site.y1()) - int64_t(site.y0()) * int64_t(site.x1());
    }
    const RootPair roots(a[0] * a[0] + b[0] * b[0], a[1] * a[1] + b[1] * b[1]);
    const Root     last(a[2] * a[2] + b[2] * b[2]);
    const One      cross[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    const double   denominator = triple_sum<3, 2>(cross, roots, last);
    if (denominator == 0.)
        return false;
    const auto weigh = [&c](const int64_t *l, Two *out) {
        for (int i = 0; i < 3; ++i) {
            const int j = i == 2 ? 0 : i + 1, k = i == 0 ? 2 : i - 1;
            out[i]      = subtract<2>(multiply(One(l[j]), One(c[k])), multiply(One(l[k]), One(c[j])));
        }
    };
    Two A[3];
    if (recompute_y) {
        weigh(b, A);
        circle.y(triple_sum<4, 3>(A, roots, last) / denominator);
    }
    if (recompute_x || recompute_lower_x) {
        weigh(a, A);
        if (recompute_x)
            circle.x(triple_sum<4, 3>(A, roots, last) / denominator);
        if (recompute_lower_x) {
            Two rest(0);
            for (int i = 0; i < 3; ++i)
                rest = add<2>(rest, multiply(A[i], One(b[i])));
            circle.lower_x(triple_sum_and_whole(A, rest, roots, last) / denominator);
        }
    }
    return true;
}

struct Nested
{
    const RootPair &roots;
    One             middle;
    Wide<4>         last;
    double          last_root, nested_root;

    Nested(const RootPair &roots, int64_t middle, const Wide<4> &last) : roots(roots), middle(middle), last(last), last_root(std::sqrt(last.value()))
    {
        const double a = roots.product_root, b = double(middle);
        nested_root    = std::sqrt(same_side(a, b) ? a + b : subtract<2>(roots.product, square(this->middle)).value() / (a - b));
    }

    template<int N> double right(const Wide<N> &factor) const { return times(times(factor.value(), last_root), nested_root); }

    double unit_sum(const Two &a, const Two &b, bool negative) const
    {
        Pair<5, 2>   pair(a, b, roots);
        const double left = pair.sum(), right = this->right(One(negative ? -1 : 1));
        if (same_side(left, right))
            return left + right;
        return roots.whole_and_product(subtract<5>(pair.squares(), multiply(last, middle)), subtract<4>(pair.doubled_product<4>(), last)) / (left - right);
    }

    double sum(const Wide<4> &a, const Wide<4> &b, const Two &factor) const
    {
        Pair<8, 4>   pair(a, b, roots);
        const double left = pair.sum(), right = this->right(factor);
        if (same_side(left, right))
            return left + right;
        const Wide<7> square = Wide<7>(multiply(Circles::square(factor), last));
        return roots.whole_and_product(subtract<8>(pair.squares(), multiply(square, middle)), subtract<7>(pair.doubled_product<7>(), square)) / (left - right);
    }

    bool sum_and_whole(const Wide<4> &a, const Wide<4> &b, const Two &factor, const Wide<4> &rest, double &out) const
    {
        Pair<8, 4>    pair(a, b, roots);
        const Wide<8> rest_square = Circles::square(rest);
        const double  first = pair.sum(), second = rest.value(), right = this->right(factor);
        const double  left = same_side(first, second) ?
             first + second :
             roots.whole_and_product(subtract<8>(pair.squares(), rest_square), pair.doubled_product<7>()) / (first - second);
        if (same_side(left, right)) {
            out = left + right;
            return true;
        }
        const Wide<7> square     = Wide<7>(multiply(Circles::square(factor), last));
        const Wide<8> scaled_a = twice(multiply(rest, a)), scaled_b = twice(multiply(rest, b));
        const Wide<8> whole      = subtract<8>(add<8>(pair.squares(), rest_square), multiply(square, middle));
        const Wide<7> product    = subtract<7>(pair.doubled_product<7>(), square);
        Pair<16, 8>   scaled(scaled_a, scaled_b, roots);
        const double  l = scaled.sum(), r = roots.whole_and_product(whole, product);
        if (!same_side(l, r))
            return false;
        out = (l + r) / (left - right);
        return true;
    }
};

template<typename Site, typename Circle>
bool point_between_parallels(const Site &site1, const Site &site2, const Site &site3, int point_index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
{
    const auto   &start1 = site2.point1(), &end1 = site2.point0(), &start2 = site3.point0();
    const int64_t x = site1.x(), y = site1.y(), a = int64_t(end1.x()) - start1.x(), b = int64_t(end1.y()) - start1.y();
    const int64_t c = b * (int64_t(start2.x()) - start1.x()) - a * (int64_t(start2.y()) - start1.y());
    const int64_t d1 = a * (y - start1.y()) - b * (x - start1.x()), d2 = b * (x - start2.x()) - a * (y - start2.y());
    const Two     radicand = multiply(One(d1), One(d2));
    if (radicand.negative())
        return false;
    const One    length(a * a + b * b), aa(a * a), ab(a * b), bb(b * b);
    const double root = std::sqrt(radicand.value()), denominator = 2. * length.value();
    const auto   sum  = [&radicand, root](const One &factor, const Two &whole) {
        const double l = times(factor.value(), root), r = whole.value();
        return same_side(l, r) ? l + r : subtract<3>(Wide<3>(multiply(square(factor), radicand)), Wide<3>(square(whole))).value() / (l - r);
    };
    const int64_t side = point_index == 2 ? 2 : -2;
    if (recompute_y) {
        const Two whole = add<2>(subtract<2>(multiply(aa, One(int64_t(start1.y()) + start2.y())), multiply(ab, One(int64_t(start1.x()) + start2.x() - x * 2))),
                                 multiply(bb, One(y * 2)));
        circle.y(sum(One(b * side), whole) / denominator);
    }
    if (recompute_x || recompute_lower_x) {
        const One    factor(a * side);
        const Two    whole = add<2>(subtract<2>(multiply(bb, One(int64_t(start1.x()) + start2.x())), multiply(ab, One(int64_t(start1.y()) + start2.y() - y * 2))),
                                    multiply(aa, One(x * 2)));
        const double first = sum(factor, whole);
        if (recompute_x)
            circle.x(first / denominator);
        if (recompute_lower_x) {
            const One    distance(c < 0 ? -c : c);
            const double second = times(distance.value(), std::sqrt(length.value()));
            double       total;
            if (same_side(first, second))
                total = first + second;
            else {
                const Wide<3> rest    = subtract<3>(add<3>(Wide<3>(multiply(square(factor), radicand)), Wide<3>(square(whole))), scale(square(distance), length.limbs[0]));
                const Two     doubled = twice(Two(multiply(factor, whole)));
                const double  l = rest.value(), r = times(doubled.value(), root);
                total = (same_side(l, r) ? l + r : subtract<6>(square(rest), multiply(square(doubled), radicand)).value() / (l - r)) / (first - second);
            }
            circle.lower_x(total / denominator);
        }
    }
    return true;
}

template<typename Site, typename Circle>
bool point_and_two_segments(const Site &site1, const Site &site2, const Site &site3, int point_index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
{
    if (!fits(site1.point0()) || !site_fits(site2) || !site_fits(site3))
        return false;
    const auto   &start1 = site2.point1(), &end1 = site2.point0(), &start2 = site3.point0(), &end2 = site3.point1();
    const int64_t a0 = int64_t(end1.x()) - start1.x(), b0 = int64_t(end1.y()) - start1.y();
    const int64_t a1 = int64_t(end2.x()) - start2.x(), b1 = int64_t(end2.y()) - start2.y();
    const int64_t orientation = a1 * b0 - a0 * b1;
    if (orientation == 0)
        return point_between_parallels(site1, site2, site3, point_index, circle, recompute_x, recompute_y, recompute_lower_x);
    const One c0(b0 * end1.x() - a0 * end1.y()), c1(a1 * end2.y() - b1 * end2.x()), turn(orientation);
    const Two ix = add<2>(multiply(One(a0), c1), multiply(One(a1), c0)), iy = add<2>(multiply(One(b0), c1), multiply(One(b1), c0));
    const Two dx = subtract<2>(ix, multiply(turn, One(site1.x()))), dy = subtract<2>(iy, multiply(turn, One(site1.y())));
    if (dx.zero() && dy.zero()) {
        const double denominator = double(orientation), x = ix.value() / denominator, y = iy.value() / denominator;
        circle                   = Circle(x, y, x);
        return true;
    }
    const auto scale_by  = [](const Two &value, int64_t factor) { return Two(multiply(value, One(factor))); };
    const Two  along0 = add<2>(scale_by(dx, a0), scale_by(dy, b0)), along1 = add<2>(scale_by(dx, a1), scale_by(dy, b1));
    const Two  across0 = subtract<2>(scale_by(dy, a0), scale_by(dx, b0)), across1 = subtract<2>(scale_by(dy, a1), scale_by(dx, b1));
    const Wide<4> last = negate(twice(multiply(across0, across1)));
    if (last.negative())
        return false;
    const bool     negative = (point_index == 2) != (orientation < 0);
    const RootPair roots(a0 * a0 + b0 * b0, a1 * a1 + b1 * b1);
    const Nested   nested(roots, a0 * a1 + b0 * b1, last);
    const double   scale = nested.unit_sum(negate(along1), negate(along0), negative), denominator = times(scale, double(orientation));
    if (denominator == 0.)
        return false;
    const Wide<3> distance = Wide<3>(add<4>(square(dx), square(dy)));
    const auto    weigh    = [&distance](int64_t factor, const Two &whole, const Two &along) { return subtract<4>(multiply(distance, One(factor)), multiply(whole, along)); };
    if (recompute_y)
        circle.y(nested.sum(weigh(b1, iy, along1), weigh(b0, iy, along0), negative ? negate(iy) : iy) / denominator);
    if (recompute_x || recompute_lower_x) {
        const Wide<4> first = weigh(a1, ix, along1), second = weigh(a0, ix, along0);
        const Two     factor = negative ? negate(ix) : ix;
        if (recompute_x)
            circle.x(nested.sum(first, second, factor) / denominator);
        if (recompute_lower_x) {
            const Wide<4> rest = multiply(distance, turn);
            double        total;
            if (!nested.sum_and_whole(first, second, factor, scale < 0 ? negate(rest) : rest, total))
                return false;
            circle.lower_x(total / denominator);
        }
    }
    return true;
}

template<typename Site, typename Circle>
bool two_points_and_segment(const Site &site1, const Site &site2, const Site &site3, int segment_index, Circle &circle, bool recompute_x, bool recompute_y, bool recompute_lower_x)
{
    if (!fits(site1.point0()) || !fits(site2.point0()) || !site_fits(site3))
        return false;
    const int64_t line_a = int64_t(site3.y1()) - site3.y0(), line_b = int64_t(site3.x0()) - site3.x1(), length = line_a * line_a + line_b * line_b;
    const int64_t vec_x = int64_t(site2.y()) - site1.y(), vec_y = int64_t(site1.x()) - site2.x();
    const int64_t sum_x = int64_t(site1.x()) + site2.x(), sum_y = int64_t(site1.y()) + site2.y();
    const int64_t theta = line_a * vec_x + line_b * vec_y, denom = vec_x * line_b - vec_y * line_a;
    const int64_t A = line_a * (int64_t(site1.x()) - site3.x1()) - line_b * (int64_t(site3.y1()) - site1.y());
    const int64_t B = line_a * (int64_t(site2.x()) - site3.x1()) - line_b * (int64_t(site3.y1()) - site2.y());
    const int64_t both = A + B;
    const Two     theta_square = square(One(theta));
    const double  length_root = std::sqrt(double(length));
    if (denom == 0) {
        const Two numer = subtract<2>(theta_square, square(One(both))), base = multiply(One(theta), One(both));
        if (base.zero())
            return false;
        const auto    weigh = [&numer, &base](int64_t sum, int64_t factor) { return add<3>(twice(multiply(base, One(sum))), multiply(numer, One(factor))); };
        const Wide<3> first = weigh(sum_x, vec_x);
        const double  inverse = 1. / base.value();
        if (recompute_x)
            circle.x(times(times(0.25, first.value()), inverse));
        if (recompute_y)
            circle.y(times(times(0.25, weigh(sum_y, vec_y).value()), inverse));
        if (recompute_lower_x) {
            const Wide<3> second = weigh(both, theta);
            const double  l = times(first.value(), length_root), r = second.value();
            const double  total = same_side(l, r) ? l + r : subtract<6>(Wide<6>(scale(square(first), uint64_t(length))), square(second)).value() / (l - r);
            circle.lower_x(times(times(0.25, total), inverse) / length_root);
        }
        return true;
    }
    const Two     denom_square = square(One(denom)), sum_square = add<2>(theta_square, denom_square);
    const Wide<4> det = twice(twice(multiply(sum_square, multiply(One(A), One(B)))));
    if (det.negative())
        return false;
    const double  det_root = std::sqrt(det.value());
    const double  inverse = 1. / double(denom), inverse_square = times(inverse, inverse);
    const Two     mixed = multiply(One(theta), One(both));
    const int64_t side  = segment_index == 2 ? -1 : 1;
    const auto    centre = [&](const Wide<3> &whole, const One &factor) {
        const double l = whole.value(), r = times(factor.value(), det_root);
        return same_side(l, r) ? l + r : subtract<6>(square(whole), multiply(square(factor), det)).value() / (l - r);
    };
    const One factor_x(vec_x * side);
    Wide<3>   whole_x;
    if (recompute_x || recompute_lower_x) {
        whole_x = add<3>(multiply(denom_square, One(sum_x)), multiply(mixed, One(vec_x)));
        if (recompute_x)
            circle.x(times(times(0.5, centre(whole_x, factor_x)), inverse_square));
    }
    if (recompute_y)
        circle.y(times(times(0.5, centre(add<3>(multiply(denom_square, One(sum_y)), multiply(mixed, One(vec_y))), One(vec_y * side))), inverse_square));
    if (recompute_lower_x) {
        const One      factor(theta * side);
        const uint64_t size       = uint64_t(length);
        const Wide<5> scaled_det = scale(det, size);
        const Wide<3> whole      = multiply(sum_square, One(both));
        const Wide<6> square0 = Wide<6>(scale(square(whole_x), size)), square1 = Wide<6>(multiply(square(factor_x), scaled_det));
        const Wide<6> square2 = square(whole), square3 = multiply(square(factor), det);
        const double  l0 = times(whole_x.value(), length_root), r0 = times(factor_x.value(), std::sqrt(scaled_det.value()));
        const double  l1 = whole.value(), r1 = times(factor.value(), det_root);
        const double  first  = same_side(l0, r0) ? l0 + r0 : subtract<6>(square0, square1).value() / (l0 - r0);
        const double  second = same_side(l1, r1) ? l1 + r1 : subtract<6>(square2, square3).value() / (l1 - r1);
        double        total;
        if (same_side(first, second))
            total = first + second;
        else {
            const Wide<6> rest = subtract<6>(subtract<6>(add<6>(square0, square1), square2), square3);
            const Wide<3> doubled = twice(Wide<3>(multiply(whole_x, factor_x)));
            const Wide<4> crossed = negate(twice(multiply(whole, factor)));
            const Wide<6> radicand = Wide<6>(scale(scaled_det, size));
            const Wide<12> rest_square = square(rest), doubled_square = multiply(square(doubled), radicand);
            const double  radicand_root = std::sqrt(radicand.value());
            const double  l = rest.value(), r = times(doubled.value(), radicand_root);
            const double  left = same_side(l, r) ? l + r : subtract<12>(rest_square, doubled_square).value() / (l - r), right = times(crossed.value(), det_root);
            double        inner;
            if (same_side(left, right))
                inner = left + right;
            else {
                const Wide<12> remainder = subtract<12>(add<12>(rest_square, doubled_square), multiply(square(crossed), det));
                const Wide<9>  product   = twice(multiply(rest, doubled));
                const double   p = remainder.value(), q = times(product.value(), radicand_root);
                if (!same_side(p, q))
                    return false;
                inner = (p + q) / (left - right);
            }
            total = inner / (first - second);
        }
        circle.lower_x(times(times(0.5, total), inverse_square) / length_root);
    }
    return true;
}

}

#endif
