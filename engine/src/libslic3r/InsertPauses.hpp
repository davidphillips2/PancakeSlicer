#pragma once

#include "ExPolygon.hpp"

#include <vector>

namespace Slic3r {

class PrintObject;
class ToolOrdering;

struct InsertPocket
{
    size_t     bottom;
    size_t     roof;
    ExPolygons outline;
};

std::vector<InsertPocket> insert_pockets(const PrintObject &object);
void                      pause_for_inserts(ToolOrdering &ordering, const PrintObject &object);

} // namespace Slic3r
