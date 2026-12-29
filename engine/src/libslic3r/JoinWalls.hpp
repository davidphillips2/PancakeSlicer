#pragma once

#include "ExtrusionEntity.hpp"

#include <vector>

namespace Slic3r {

struct JoinedWalls
{
    size_t              first = 0;
    std::vector<size_t> members;
    ExtrusionPaths      paths;
    std::vector<bool>   slow;
};

std::vector<JoinedWalls> join_touching_hole_walls(const std::vector<const ExtrusionEntity *> &walls, size_t layer_id, double small_length, const Point &from);

} // namespace Slic3r
