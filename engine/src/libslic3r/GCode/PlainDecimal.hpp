#ifndef slic3r_PlainDecimal_hpp_
#define slic3r_PlainDecimal_hpp_

#include <array>
#include <cstddef>
#include <cstdint>

namespace Slic3r {

inline const char *read_plain_decimal(const char *c, double &value)
{
    static constexpr std::array<double, 16> powers = { 1., 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15 };
    const bool negative = *c == '-';
    c += negative;
    uint64_t    digits = 0;
    const char *start  = c;
    for (unsigned digit; (digit = unsigned(*c) - unsigned('0')) < 10u; ++c)
        digits = digits * 10 + digit;
    std::ptrdiff_t count = c - start, fraction = 0;
    if (*c == '.') {
        start = ++c;
        for (unsigned digit; (digit = unsigned(*c) - unsigned('0')) < 10u; ++c)
            digits = digits * 10 + digit;
        fraction = c - start;
        count += fraction;
    }
    if (count == 0 || count > 15)
        return nullptr;
    value = double(digits) / powers[size_t(fraction)];
    if (negative)
        value = -value;
    return c;
}

}

#endif
