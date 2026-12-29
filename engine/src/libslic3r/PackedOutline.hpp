#pragma once

#include "Line.hpp"

#include <cstdint>
#include <vector>

namespace Slic3r::AABBTreeLines {

class PackedOutline
{
public:
    struct alignas(64) Segments {
        double ax[8], ay[8], bx[8], by[8];
    };

    struct alignas(64) Node {
        double low_x[8], high_x[8], low_y[8], high_y[8];
        int32_t child[8];
    };

    static bool enabled();
    bool build(const Linesf &lines, bool gaps = false);
    bool empty() const { return nodes.empty(); }
    int faces_wall(const Vec2d &point, double half_width, double inset) const;
    double nearest(const Vec2d &point) const;
    double distance(const Vec2d &point, int side = 0) const;

private:
    struct Bounds {
        double low[2], high[2];
        int32_t index;
    };

    int32_t branch(Bounds *first, Bounds *last);
    size_t band(double y) const;
    std::vector<Segments> segments;
    std::vector<Node> nodes;
    std::vector<Node> slabs;
    std::vector<size_t> offsets;
    double bottom = 0., scale = 0.;
};

}
