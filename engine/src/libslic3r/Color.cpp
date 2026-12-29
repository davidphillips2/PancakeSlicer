#include "Color.hpp"

#include <cctype>

namespace Slic3r {

std::optional<RGBA> decode_color(const std::string &hex)
{
    if ((hex.size() != 7 && hex.size() != 9) || hex.front() != '#')
        return std::nullopt;
    const auto digit = [](char c) {
        return !std::isxdigit((unsigned char)(c)) ? -1 : c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
    };
    RGBA color{ 0.f, 0.f, 0.f, 1.f };
    for (size_t i = 0; 2 * i + 2 < hex.size(); ++i)
        if (const int high = digit(hex[2 * i + 1]), low = digit(hex[2 * i + 2]); high >= 0 && low >= 0)
            color[i] = float(high * 16 + low) * (1.f / 255.f);
    return color;
}

}
