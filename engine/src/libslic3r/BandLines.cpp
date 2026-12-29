#include "BandLines.hpp"

#include "ClipperUtils.hpp"
#include "Layer.hpp"
#include "Point.hpp"
#include "Polygon.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>

namespace Slic3r {

ExPolygons bands_of(const Layer &layer)
{
    ExPolygons bands;
    for (const ExPolygon &island : layer.lslices) {
        const double outline = std::abs(island.contour.area());
        double       area    = outline, edge = island.contour.length();
        ExPolygon    solid(island.contour);
        for (const Polygon &hole : island.holes)
            if (const double size = std::abs(hole.area()); size > 0.05 * outline) {
                area -= size;
                edge += hole.length();
                solid.holes.emplace_back(hole);
            }
        const double width = 2. * area / edge, length = 0.5 * edge;
        if (width < scale_(30.) && length > 8. * width && offset_ex(solid, -float(width), jtRound, scale_(0.1)).empty())
            bands.emplace_back(island);
    }
    return bands;
}

static void start_ring_at(ThickPolyline &ring, double along)
{
    size_t i = 0;
    for (; i + 2 < ring.points.size(); ++i) {
        const double edge = (ring.points[i + 1] - ring.points[i]).cast<double>().norm();
        if (along <= edge)
            break;
        along -= edge;
    }
    const Vec2d  a  = ring.points[i].cast<double>(), ab = ring.points[i + 1].cast<double>() - a;
    const double t  = std::clamp(along / std::max(1., ab.norm()), 0., 1.);
    const Point  at = (a + t * ab).cast<coord_t>();
    if (at != ring.points[i]) {
        if (at != ring.points[i + 1]) {
            const coordf_t width = ring.width[2 * i] + t * (ring.width[2 * i + 1] - ring.width[2 * i]);
            ring.points.insert(ring.points.begin() + i + 1, at);
            ring.width.insert(ring.width.begin() + 2 * i + 1, 2, width);
        }
        ++i;
    }
    if (i == 0 || i + 1 == ring.points.size())
        return;
    ring.points.pop_back();
    std::rotate(ring.points.begin(), ring.points.begin() + i, ring.points.end());
    std::rotate(ring.width.begin(), ring.width.begin() + 2 * i, ring.width.end());
    ring.points.emplace_back(ring.points.front());
}

void spread_ring_starts(ThickPolylines &rings, size_t first, size_t layer_id)
{
    for (size_t i = first; i < rings.size(); ++i) {
        ThickPolyline &ring = rings[i];
        if (ring.points.size() < 4 || ring.points.front() != ring.points.back() || ring.width.size() != 2 * (ring.points.size() - 1))
            continue;
        const double around = 0.7548777 * double(i - first) + 0.5698403 * double(layer_id);
        start_ring_at(ring, (around - std::floor(around)) * ring.length());
    }
}

} // namespace Slic3r
