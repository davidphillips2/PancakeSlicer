#pragma once

#include <string>

namespace Slic3r {

class PrintObject;

struct BrickReport
{
    std::string skipped;
    std::string limited;
};

bool        brick_walls_enabled(const PrintObject &object);
BrickReport lay_brick_walls(PrintObject &object);

} // namespace Slic3r
