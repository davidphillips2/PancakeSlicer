#pragma once

#include "Point.hpp"

#include <vector>

namespace Slic3r {

class PrintObject;

struct RoundHole
{
    Vec3d  from, to;
    double radius;
};

std::vector<RoundHole> find_round_holes(const PrintObject &object);

} // namespace Slic3r
