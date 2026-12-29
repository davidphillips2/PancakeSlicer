#ifndef slic3r_Color_hpp_
#define slic3r_Color_hpp_

#include <array>
#include <optional>
#include <string>

namespace Slic3r {
using RGB = std::array<float, 3>;
using RGBA = std::array<float, 4>;

std::optional<RGBA> decode_color(const std::string &hex);
}

#endif
