//Copyright (c) 2021 Ultimaker B.V.
//CuraEngine is released under the terms of the AGPLv3 or higher.

#ifndef UTILS_SQUARE_GRID_H
#define UTILS_SQUARE_GRID_H

#include <stdint.h>
#include <cassert>
#include <vector>
#include <functional>
#include <utility>
#include <cinttypes>

#include "../../Point.hpp"
#include "libslic3r/libslic3r.h"

namespace Slic3r::Arachne {

class SquareGrid
{
public:
    SquareGrid(const coord_t cell_size);

    coord_t getCellSize() const;

    using GridPoint = Point;
    using grid_coord_t = coord_t;

    bool processLineCells(const std::pair<Point, Point> line, const std::function<bool (GridPoint)>& process_cell_func);

    bool processLineCells(const std::pair<Point, Point> line, const std::function<bool (GridPoint)>& process_cell_func) const;

    std::pair<GridPoint, GridPoint> nearbyCells(const Point &query_pt, coord_t radius) const;

    template<typename Process> bool processNearby(const Point &query_pt, coord_t radius, Process &&process_func) const
    {
        const auto [min_grid, max_grid] = nearbyCells(query_pt, radius);
        for (coord_t grid_y = min_grid.y(); grid_y <= max_grid.y(); ++grid_y)
            for (coord_t grid_x = min_grid.x(); grid_x <= max_grid.x(); ++grid_x)
                if (!process_func(GridPoint(grid_x, grid_y)))
                    return false;
        return true;
    }

    GridPoint toGridPoint(const Vec2i64 &point) const;

    grid_coord_t toGridCoord(const int64_t &coord) const;

    coord_t toLowerCoord(const grid_coord_t &grid_coord) const;

protected:
    coord_t cell_size;

    grid_coord_t nonzeroSign(grid_coord_t z) const;
};

}

#endif
