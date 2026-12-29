#pragma once

#include "Point.hpp"

namespace Slic3r {

class PrintObject;

Points lifting_edges(const PrintObject &object, double shrink_stress, double grip, bool always);

} // namespace Slic3r
